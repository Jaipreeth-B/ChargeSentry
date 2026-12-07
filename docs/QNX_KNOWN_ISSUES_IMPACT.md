# QNX SDP 8.0 known issues (edition of 24 Nov 2026) and how ChargeSentry handles them

The attached *QNX SDP 8.0: Known Issues* list was checked against every QNX
facility this project uses. Issues that do not apply (graphics, SMMU, PTP,
specific NIC drivers, filesystems, ...) are left out.

| Ref | Issue (summary) | Impact on ChargeSentry | What the code / guide does |
|---|---|---|---|
| 2967436, 2968229 | Serial transfer errors with **software flow control** (x86_64 and AArch64) | Pi ↔ Uno serial link | `serial_link.cpp` clears `IXON/IXOFF/IXANY` and hardware flow bits (`IHFLOW/OHFLOW`, `CRTSCTS`). Each frame carries a CRC, and the Uno ignores bad frames |
| 2951223 | `alarm()` can crash the kernel when called concurrently | Timers | No `alarm()` anywhere. The isolator uses `timer_create()` delivering a **pulse** to its own channel |
| 2951477 | Timer firing during an out-of-memory condition can crash the system (fixed in Kernel Update build 163) | Periodic freshness timer | Install the kernel update. The isolator allocates nothing per sample. The bounded log queue drops records instead of growing |
| 2950602 | `fork()`/`posix_spawn()` may not release resources on error (fixed, Kernel Update 163) | `cs_supervisor` restarts monitors | Install the update. The supervisor has back-off and gives up after `--max-restarts` |
| 3026493 | `posix_spawn()` with QNX `SETCWD` + `SETCONTAINERID` flags fails when root is `/` | Supervisor | Plain `posix_spawnp()`, no extended flags |
| 2937343 | C++ objects **cannot be linked with `-static`** | Build | Makefile and `build_qnx.bat` link dynamically |
| 2945645 | libc++ has no `<format>` | C++ code | Not used. `snprintf` everywhere |
| 2950396 / 2950560 | libc++ `ostream <<` can make compile times very long | C++ code | No iostreams. Plain `printf`/`snprintf` |
| 2943012 | libc++ `remove_all()` fails with symlinks | — | Not used |
| 2948555 | `open(O_NONBLOCK)` on some non-socket devices returns blocking I/O | Serial/FIFO fds | `O_NONBLOCK` is set with `fcntl()` **after** `open()` |
| 3014662, 3034444 | UNIX-domain `getsockname()` path termination/length quirks | POSIX IPC fallback only | `sockaddr_un` is zero-initialised. `getsockname()` is never used. On QNX the native message passing path is the default |
| 3021843 | Multiple blocking calls on one socket can exhaust io-sock threads | `cs_bay1_net` UDP socket | One thread per socket, with `poll()` before each `recvfrom()` |
| 2967442 | Networking stack unresponsive if its runmask excludes CPUs | Pi networking | ChargeSentry never changes runmasks. Do not restrict `io-sock` |
| 3014828 | `devs-ure.so` USB-Ethernet interface may not answer until outbound traffic | Only if you use a USB Ethernet dongle | Use the Pi's built-in Ethernet. If not, ping a peer from the target first |
| 2926700 | SDP 8 server boost applies to only one server thread | Isolator priority | The isolator's decision loop is a single receive thread with an explicit priority (30). Monitors run at the default (10) |
| 2934807 | Same-priority non-cancellation `MsgSend*` variants are queued at the end | Message ordering | No ordering assumptions between processes. Freshness uses receive time and sequence numbers |
| 2928906 | `ChannelCreate()` returns ENOMEM instead of EAGAIN | Error text only | `name_attach()` errors are printed with `strerror()` and the process exits non-zero |
| 3024848 | Some USB dongles not detected on x86 | Uno passthrough to the VirtualBox VM | The real Uno goes on the Pi. The VM uses `cs_uno_sim` (same firmware core) |
| 3024720 | `mkqnximage` images lack `sshd-auth` with OpenSSH 10.3p1 → SSH fails | Copying binaries to the VM | Workaround snippets in `VIRTUALBOX_SETUP.md` §5 |
| 2949675 | `pdebug` via `qconn` unreliable | Debugging | If you debug, launch `pdebug` directly |
| 2978775 | No backtrace for AArch64 binaries built with pointer authentication | Debugging on the Pi | Debug builds without PAC flags (the defaults here add none) |
| 2977528 | Windows host: "could not convert '$l' from host encoding" warning | Windows command prompt | Harmless, ignore |
| 2978676, 2978692 | RPi4 Wi-Fi: no EAP/PEAP, no P2P | Pi networking | The Pi uses **Ethernet** to the router. Only the ESP32 uses Wi-Fi (WPA2-PSK) |

## Things I could not verify from here

* Exact `devc-serusb` startup on the Pi Quick Start image. Check
  `ls /dev/serusb*` once the Uno is plugged in.
* Default user, password and writable directory of your Quick Start image. Use
  what its documentation or boot banner says.
* The QNX docs site was unreachable from the environment where this project was
  written. The QNX-specific code follows the documented QNX 8.0 APIs
  (`name_attach`, `MsgReceive`, `SIGEV_PULSE_INIT`, `TimerTimeout`, ...) and was
  syntax-checked against stub headers only. The first `build_qnx.bat` run is the
  real check.
