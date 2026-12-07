// cs_isolator - the ChargeSentry QNX decision process.
//
//  * Receives numbered samples from the bay monitors via QNX message passing.
//  * A periodic timer pulse checks sample freshness even when nothing arrives.
//  * Decides which bay may stay ON (bay_logic.hpp) and latches trips.
//  * Sends the Uno a changing heartbeat + permitted relay states every
//    --hb-ms, and immediately whenever an output changes.
//  * Watches the Uno's acknowledgements: if the Uno reports it tripped (or the
//    link goes silent) every ON bay is tripped and must be re-armed.
//  * Logging runs in a lower-priority thread and never blocks decisions.
#include <signal.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "UnoWatchdogCore.h"
#include "chargesentry/args.hpp"
#include "chargesentry/bay_logic.hpp"
#include "chargesentry/clock.hpp"
#include "chargesentry/event_log.hpp"
#include "chargesentry/ipc.hpp"
#include "chargesentry/protocol.hpp"
#include "chargesentry/sched.hpp"
#include "chargesentry/serial_link.hpp"

using namespace cs;

namespace {

volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

void usage() {
    std::printf(
        "cs_isolator [options]\n"
        "  --stale-ms N            max age of last valid sample (default 3000)\n"
        "  --trip-c T              over-temperature trip limit, C (default 50.0)\n"
        "  --rearm-c T             re-arm allowed only below this, C (default 45.0)\n"
        "  --invalid-streak N      consecutive invalid samples that trip (default 3)\n"
        "  --tick-ms N             freshness check period (default 100)\n"
        "  --hb-ms N               heartbeat/command period to the Uno (default 200)\n"
        "  --serial SPEC           /dev/serusb1 | fifo:/tmp/cs_uno | none (default none)\n"
        "  --baud N                serial baud (default 115200)\n"
        "  --uno-ack-timeout-ms N  Uno silence that trips ON bays (default 1500)\n"
        "  --log FILE              CSV event log (default chargesentry_events.csv)\n"
        "  --prio N                decision thread priority (default 30)\n"
        "  --log-prio N            logger thread priority (default 10)\n"
        "  --verbose               log every accepted sample\n"
        "  --no-safe-exit          on SIGINT/SIGTERM exit WITHOUT sending OFF/OFF\n"
        "                          (leave the cutoff to the Uno watchdog)\n");
}

// State shared with the serial reader thread (lock-free).
struct UnoShared {
    std::atomic<uint64_t> last_rx_ms{0};
    std::atomic<char> mode{'?'};
    std::atomic<int> relay1{0};
    std::atomic<int> relay2{0};
    std::atomic<uint32_t> last_rtt_ms{0};
    std::atomic<uint32_t> change_hb{0x10000};  // hb of last output change
    std::atomic<uint32_t> sent_hb[64];
    std::atomic<uint64_t> sent_us[64];
    UnoShared() {
        for (int i = 0; i < 64; ++i) {
            sent_hb[i].store(0x10000);
            sent_us[i].store(0);
        }
    }
};

void readerThread(SerialLink* link, UnoShared* uno, EventLog* log, int prio, std::atomic<bool>* run) {
    setCurrentThreadPriority(prio, nullptr);
    char buf[128];
    char line[96];
    std::size_t len = 0;
    bool overflow = false;
    char last_mode = '?';
    while (run->load()) {
        long n = link->read(buf, sizeof(buf), 100);
        if (n < 0) {
            sleepMs(100);
            continue;
        }
        for (long i = 0; i < n; ++i) {
            char c = buf[i];
            if (c == '\r') continue;
            if (c != '\n') {
                if (len < sizeof(line) - 1) {
                    line[len++] = c;
                } else {
                    overflow = true;
                }
                continue;
            }
            line[len] = '\0';
            UnoReport rep;
            bool ok = !overflow && len > 0 && parseUnoReport(line, len, &rep);
            len = 0;
            overflow = false;
            if (!ok) continue;
            uint64_t now_ms = monoMs();
            uno->mode.store(rep.mode);
            uno->relay1.store(rep.relay1 ? 1 : 0);
            uno->relay2.store(rep.relay2 ? 1 : 0);
            uno->last_rx_ms.store(now_ms);
            if (rep.kind == 'A') {
                int slot = rep.hb % 64;
                if (uno->sent_hb[slot].load() == rep.hb) {
                    uint64_t rtt_us = monoUs() - uno->sent_us[slot].load();
                    uno->last_rtt_ms.store(static_cast<uint32_t>(rtt_us / 1000));
                    if (uno->change_hb.load() == rep.hb) {
                        log->record(now_ms, 0, "UNO_ACK", "", "", "", -1, static_cast<long>(rtt_us / 1000),
                                    "Uno applied r1=%d r2=%d mode=%c hb=%u rtt_us=%llu", rep.relay1, rep.relay2,
                                    rep.mode, rep.hb, static_cast<unsigned long long>(rtt_us));
                    }
                }
            }
            if (rep.mode != last_mode) {
                log->record(now_ms, 0, "UNO_MODE", rep.mode == 'T' ? "UNO_WATCHDOG" : "", "", "", -1, -1,
                            "Uno mode %c -> %c (B=boot R=running T=watchdog tripped)", last_mode, rep.mode);
                last_mode = rep.mode;
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    if (args.has("help") || args.has("h")) {
        usage();
        return 0;
    }

    LogicConfig lc;
    lc.stale_ms = static_cast<uint32_t>(args.num("stale-ms", 3000));
    lc.trip_c_x10 = static_cast<int32_t>(args.real("trip-c", 50.0) * 10.0 + (args.real("trip-c", 50.0) >= 0 ? 0.5 : -0.5));
    lc.rearm_max_c_x10 =
        static_cast<int32_t>(args.real("rearm-c", 45.0) * 10.0 + (args.real("rearm-c", 45.0) >= 0 ? 0.5 : -0.5));
    lc.invalid_streak = static_cast<uint32_t>(args.num("invalid-streak", 3));
    const uint32_t tick_ms = static_cast<uint32_t>(args.num("tick-ms", 100));
    const uint32_t hb_ms = static_cast<uint32_t>(args.num("hb-ms", 200));
    const std::string serial_spec = args.str("serial", "none");
    const int baud = static_cast<int>(args.num("baud", 115200));
    const uint32_t uno_ack_timeout = static_cast<uint32_t>(args.num("uno-ack-timeout-ms", 1500));
    const std::string log_path = args.str("log", "chargesentry_events.csv");
    const int prio = static_cast<int>(args.num("prio", 30));
    const int log_prio = static_cast<int>(args.num("log-prio", 10));
    const bool verbose = args.has("verbose");
    const bool safe_exit = !args.has("no-safe-exit");
    const std::string service = args.str("name", proto::kServiceName);

    if (lc.rearm_max_c_x10 > lc.trip_c_x10) {
        std::fprintf(stderr, "--rearm-c must not exceed --trip-c\n");
        return 2;
    }

    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // no SA_RESTART: MsgReceive/poll return EINTR
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);

    std::string err;
    EventLog log;
    if (!log.start(log_path, log_prio, true, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    SerialLink link;
    if (!link.open(serial_spec, baud, true, err)) {
        std::fprintf(stderr, "serial: %s\n", err.c_str());
        log.stop();
        return 1;
    }
    const bool have_uno = link.mode() != SerialLink::Mode::None;

    ipc::Server server;
    if (!server.open(service.c_str(), tick_ms, err)) {
        std::fprintf(stderr, "ipc: %s\n", err.c_str());
        log.stop();
        return 1;
    }

    std::string perr;
    if (!setCurrentThreadPriority(prio, &perr)) {
        std::fprintf(stderr, "warning: %s (continuing at default priority)\n", perr.c_str());
    }

    UnoShared uno;
    std::atomic<bool> reader_run{true};
    std::thread reader;
    if (have_uno) reader = std::thread(readerThread, &link, &uno, &log, prio > 10 ? prio - 5 : prio, &reader_run);

    Bay bays[proto::kNumBays] = {Bay(1, lc), Bay(2, lc)};
    EventSink events;
    const uint64_t start_ms = monoMs();
    uint16_t hb = 0;
    uint64_t last_hb_ms = 0;
    bool last_r1 = false, last_r2 = false;

    char tb[16], tb2[16];
    log.record(start_ms, 0, "START", "CONTROLLER_START", "", "", lc.stale_ms, -1,
               "cs_isolator up: stale=%ums trip=%s rearm<%s tick=%ums hb=%ums serial=%s uno_ack_timeout=%ums",
               lc.stale_ms, fmtTemp(tb, sizeof(tb), lc.trip_c_x10), fmtTemp(tb2, sizeof(tb2), lc.rearm_max_c_x10),
               tick_ms, hb_ms, serial_spec.c_str(), uno_ack_timeout);

    auto sendCommand = [&](uint64_t now_ms, bool change) {
        bool r1 = bays[0].output(), r2 = bays[1].output();
        ++hb;
        char frame[32];
        std::size_t n = formatCommand(frame, sizeof(frame), hb, r1, r2);
        int slot = hb % 64;
        uno.sent_hb[slot].store(hb);
        uno.sent_us[slot].store(monoUs());
        if (change) uno.change_hb.store(hb);
        bool ok = link.write(frame, n);
        last_hb_ms = now_ms;
        if (change) {
            log.record(now_ms, 0, "OUTPUT", "", "", "", -1, -1, "command r1=%d r2=%d hb=%u%s", r1, r2, hb,
                       ok ? "" : " (serial write FAILED)");
        }
    };

    auto unoLinkOk = [&](uint64_t now_ms, const char** why) -> bool {
        if (!have_uno) return true;
        uint64_t rx = uno.last_rx_ms.load();
        if (rx == 0) {
            *why = "waiting for first Uno acknowledgement";
            return false;
        }
        if (now_ms - rx > uno_ack_timeout) {
            *why = "Uno link silent";
            return false;
        }
        if (uno.mode.load() != 'R') {
            *why = "Uno not in RUNNING mode yet (needs OFF/OFF handshake)";
            return false;
        }
        return true;
    };

    auto flushEvents = [&]() {
        for (const Event& e : events) {
            char t[16] = "";
            if (e.has_temp) fmtTemp(t, sizeof(t), e.temp_c_x10);
            const char* src = proto::sourceName(e.source);
            switch (e.kind) {
                case EventKind::Trip:
                    log.record(e.t_ms, e.bay, "TRIP", faultName(e.fault), src, t, lc.stale_ms,
                               e.elapsed_ms == UINT32_MAX ? -1 : static_cast<long>(e.elapsed_ms),
                               "Bay %d OFF: %s (last valid sample %ld ms ago)", e.bay, e.detail,
                               e.elapsed_ms == UINT32_MAX ? -1L : static_cast<long>(e.elapsed_ms));
                    break;
                case EventKind::Rearmed:
                    log.record(e.t_ms, e.bay, "REARM", "", src, t, lc.stale_ms, -1, "Bay %d re-armed -> ON", e.bay);
                    break;
                case EventKind::RearmRejected:
                    log.record(e.t_ms, e.bay, "REARM_REJECTED", faultName(e.fault), src, t, lc.stale_ms, -1,
                               "Bay %d stays OFF: %s", e.bay, e.detail);
                    break;
                default:
                    log.record(e.t_ms, e.bay, eventKindName(e.kind), "", src, t, -1, -1, "%s", e.detail);
                    break;
            }
        }
        events.clear();
    };

    auto afterChange = [&](uint64_t now_ms) {
        flushEvents();
        bool r1 = bays[0].output(), r2 = bays[1].output();
        if (r1 != last_r1 || r2 != last_r2) {
            last_r1 = r1;
            last_r2 = r2;
            sendCommand(now_ms, true);  // do not wait for the next heartbeat slot
        }
    };

    std::printf("cs_isolator: serving '%s'. Bays start DISARMED; re-arm with `cs_ctl rearm all`.\n",
                service.c_str());
    std::fflush(stdout);

    while (!g_stop) {
        ipc::Incoming in = server.wait();
        uint64_t now = monoMs();

        if (in.kind == ipc::Incoming::Interrupted) continue;
        if (in.kind == ipc::Incoming::Error) {
            std::fprintf(stderr, "ipc wait error: %s\n", std::strerror(in.err));
            sleepMs(10);
            continue;
        }

        if (in.kind == ipc::Incoming::Tick) {
            for (Bay& b : bays) b.onTick(now, events);
            if (have_uno) {
                const char* why = "";
                uint64_t rx = uno.last_rx_ms.load();
                bool any_on = bays[0].output() || bays[1].output();
                char mode = uno.mode.load();
                if (any_on && rx != 0 && now - rx <= uno_ack_timeout && mode != 'R') {
                    // The Uno tripped or refused ON: latch both bays.
                    for (Bay& b : bays)
                        if (b.output()) b.trip(Fault::UnoWatchdog, now, events, "Uno reported watchdog trip");
                } else if (any_on && !unoLinkOk(now, &why)) {
                    for (Bay& b : bays)
                        if (b.output()) b.trip(Fault::UnoLinkLost, now, events, why);
                }
            }
            afterChange(now);
            if (now - last_hb_ms >= hb_ms) sendCommand(now, false);
            continue;
        }

        // ---- message from a bay monitor, the supervisor or cs_ctl ----
        const proto::MsgHeader* hdr = static_cast<const proto::MsgHeader*>(in.data);
        if (in.len < sizeof(proto::MsgHeader) || hdr->version != proto::kVersion) {
            server.replyError(in.handle, EINVAL);
            continue;
        }
        proto::Reply rep{};
        switch (hdr->type) {
            case proto::kMsgSample: {
                if (in.len < sizeof(proto::SampleMsg)) {
                    server.replyError(in.handle, EINVAL);
                    break;
                }
                proto::SampleMsg m;
                std::memcpy(&m, in.data, sizeof(m));
                if (m.bay < 1 || m.bay > proto::kNumBays) {
                    server.replyError(in.handle, EINVAL);
                    break;
                }
                SampleIn s;
                s.session = m.session;
                s.seq = m.seq;
                s.temp_c_x10 = m.temp_c_x10;
                s.valid = m.valid != 0;
                s.source = static_cast<proto::Source>(m.source);
                Bay& b = bays[m.bay - 1];
                SampleVerdict v = b.onSample(s, now, events);
                server.reply(in.handle, &rep, sizeof(rep));  // reply first, then log
                char t[16];
                fmtTemp(t, sizeof(t), m.temp_c_x10);
                bool notable = v != SampleVerdict::Accepted && v != SampleVerdict::AcceptedNewSession;
                if (verbose || notable) {
                    log.record(now, m.bay, notable ? "SAMPLE_IGNORED" : "SAMPLE", verdictName(v),
                               proto::sourceName(s.source), s.valid ? t : "", lc.stale_ms, -1,
                               "seq=%u session=%08X valid=%d", m.seq, m.session, m.valid);
                }
                afterChange(now);
                break;
            }
            case proto::kMsgRearm:
            case proto::kMsgManualTrip:
            case proto::kMsgMonitorHealth: {
                if (in.len < sizeof(proto::BayCommandMsg)) {
                    server.replyError(in.handle, EINVAL);
                    break;
                }
                proto::BayCommandMsg m;
                std::memcpy(&m, in.data, sizeof(m));
                if (m.bay > proto::kNumBays) {
                    server.replyError(in.handle, EINVAL);
                    break;
                }
                std::string text;
                int status = 0;
                for (int i = 0; i < proto::kNumBays; ++i) {
                    if (m.bay != 0 && m.bay != i + 1) continue;
                    Bay& b = bays[i];
                    char part[96];
                    if (hdr->type == proto::kMsgRearm) {
                        const char* why_uno = "";
                        bool uno_ok = unoLinkOk(now, &why_uno);
                        const char* why = "";
                        bool on = b.rearm(now, events, &why, uno_ok, why_uno);
                        if (!on) status = EAGAIN;
                        std::snprintf(part, sizeof(part), "bay %d: %s%s%s; ", i + 1, on ? "ON" : "REJECTED",
                                      *why ? " - " : "", why);
                    } else if (hdr->type == proto::kMsgManualTrip) {
                        b.trip(Fault::ManualStop, now, events, "operator manual stop");
                        std::snprintf(part, sizeof(part), "bay %d: OFF (manual stop); ", i + 1);
                    } else {
                        b.setMonitorHealthy(m.arg != 0, now, events);
                        std::snprintf(part, sizeof(part), "bay %d: monitor %s; ", i + 1,
                                      m.arg ? "healthy" : "FAILED");
                    }
                    text += part;
                }
                rep.status = status;
                std::snprintf(rep.text, sizeof(rep.text), "%s", text.c_str());
                server.reply(in.handle, &rep, sizeof(rep));
                afterChange(now);
                break;
            }
            case proto::kMsgStatus: {
                proto::StatusReply st{};
                st.uptime_ms = static_cast<uint32_t>(now - start_ms);
                st.stale_ms = lc.stale_ms;
                st.trip_c_x10 = lc.trip_c_x10;
                st.rearm_max_c_x10 = lc.rearm_max_c_x10;
                st.heartbeat = hb;
                st.serial_mode = static_cast<uint8_t>(link.mode());
                st.uno_mode = static_cast<uint8_t>(have_uno ? uno.mode.load() : '-');
                st.uno_relay1 = static_cast<uint8_t>(uno.relay1.load());
                st.uno_relay2 = static_cast<uint8_t>(uno.relay2.load());
                const char* why = "";
                st.uno_link_ok = unoLinkOk(now, &why) ? 1 : 0;
                uint64_t rx = uno.last_rx_ms.load();
                st.uno_ack_age_ms = rx ? static_cast<uint32_t>(now - rx) : UINT32_MAX;
                st.uno_last_rtt_ms = uno.last_rtt_ms.load();
                st.log_dropped = log.dropped();
                for (int i = 0; i < proto::kNumBays; ++i) {
                    const Bay& b = bays[i];
                    proto::BayStatus& o = st.bays[i];
                    o.bay = static_cast<uint8_t>(i + 1);
                    o.state = static_cast<uint8_t>(b.state());
                    o.fault = static_cast<uint8_t>(b.fault());
                    o.source = static_cast<uint8_t>(b.lastSource());
                    o.has_sample = b.hasValidSample();
                    o.monitor_failed = b.monitorFailed();
                    o.output_on = b.output();
                    o.last_temp_c_x10 = b.lastTemp();
                    o.sample_age_ms = b.ageMs(now);
                    o.accepted = b.accepted();
                    o.duplicates = b.duplicates();
                    o.invalid = b.invalid();
                    o.trips = b.trips();
                    o.last_seq = b.lastSeq();
                }
                server.reply(in.handle, &st, sizeof(st));
                break;
            }
            default:
                server.replyError(in.handle, ENOSYS);
                break;
        }
    }

    uint64_t now = monoMs();
    if (safe_exit) {
        for (Bay& b : bays)
            if (b.output()) b.trip(Fault::ManualStop, now, events, "controller shutting down");
        flushEvents();
        sendCommand(now, true);
        log.record(now, 0, "STOP", "", "", "", -1, -1, "clean shutdown: OFF/OFF sent to Uno");
    } else {
        log.record(now, 0, "STOP", "", "", "", -1, -1, "shutdown without OFF command (--no-safe-exit)");
    }
    server.close();
    reader_run.store(false);
    if (reader.joinable()) reader.join();
    link.close();
    log.stop();
    return 0;
}
