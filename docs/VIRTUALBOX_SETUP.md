# Running QNX SDP 8.0 in Oracle VirtualBox (Windows laptop)

This is build phase 1 of the ChargeSentry guide. You only need the laptop: the
VirtualBox target runs the decision logic with simulators in place of the Uno
and the ESP32. The Raspberry Pi comes later (section 9).

> **Status:** these steps were written from the QNX 8.0 tool flow and have not
> been run end to end on your machine. Menu names can differ slightly between
> Toolkit versions. If a step does not match what you see, note the exact
> message and screen before changing anything.

---

## 1. Prepare Windows

1. **Enable hardware virtualisation** (Intel VT-x / AMD-V) in the BIOS/UEFI.
   Check it in Task Manager → Performance → CPU → "Virtualization: Enabled".
2. **Hyper-V conflicts:** if *Hyper-V*, *Virtual Machine Platform* or *WSL2*
   are enabled, VirtualBox falls back to a slow mode or refuses to start
   64-bit guests. Either accept the slowdown or turn them off in
   "Turn Windows features on or off" and reboot.
3. Keep ~10 GB free disk space.

## 2. Install the QNX tools

1. Create a **myQNX account** and obtain a licence. The free non-commercial
   licence (QNX Everywhere) is enough for this project.
2. Install **QNX Software Center**, sign in, and install
   **QNX Software Development Platform 8.0**, for example to
   `C:\Users\<you>\qnx800`.
3. In Software Center, also install the latest SDP 8.0 updates. Fixed issues in
   the Known Issues list point to these updates, for example the Kernel
   Update (Build 163).

## 3. Install VirtualBox and VS Code

1. Install **Oracle VirtualBox 7.x**. The Extension Pack is only needed for
   USB 2/3 passthrough, and this guide does not use passthrough (see section 8).
2. Install **Visual Studio Code**, then the **QNX Toolkit** extension from the
   Extensions view (search "QNX").
3. Open VS Code settings, search "QNX", and set the **SDP path** to your
   install folder (`C:\Users\<you>\qnx800`).

## 4. Create and start the QNX virtual target

**Toolkit way (recommended, as in the build guide):**

1. Click the QNX icon in the VS Code activity bar to open the **QNX TARGETS** view.
2. Choose **Create New QNX Virtual Machine** (the "+" button).
3. Platform **vbox**, architecture **x86_64**, name e.g. `qnxvbox`.
4. The Toolkit generates the image with `mkqnximage` and registers the VM in
   VirtualBox. Start it from the QNX TARGETS view. VirtualBox opens a console
   window showing the QNX boot.

**Command-line alternative** (if your SDP has `mkqnximage` on the PATH):

```bat
C:\Users\<you>\qnx800\qnxsdp-env.bat
mkdir C:\qnxvm\chargesentry
cd C:\qnxvm\chargesentry
mkqnximage --type=vbox --arch=x86_64 --build --run
```

Run `mkqnximage --help` to see the options your version supports (IP address,
hostname, SSH key, data partition size, ...).

## 5. Log in and find the IP address

* In the VirtualBox console log in as **root**. `mkqnximage` images default to
  `root/root` and `qnxuser/qnxuser`. The boot banner or the Toolkit shows
  the actual values. Change them if the VM will ever be reachable from a network.
* Type `ifconfig`. The VM's first adapter is on the VirtualBox **host-only**
  network, normally `192.168.56.x`.
* From Windows: `ping 192.168.56.101` (use your address).
* Writable places on the target: the user's home (for example
  `/data/home/qnxuser`; check with `echo $HOME`) and `/tmp` (RAM, cleared on reboot).

### If `ssh`/`scp` to the VM fails

QNX SDP 8.0 known issue **3024720**: `mkqnximage` images built with
OpenSSH 10.3p1 lack `sshd-auth`. Workaround from the Known Issues list:
in the VM image directory create

```
local/snippets/ifs_env.custom      ->  procmgr_symlink /system/bin/sshd-auth /usr/libexec/sshd-auth
local/snippets/system_files.custom ->  bin/sshd-auth=usr/libexec/sshd-auth
```

then rebuild the image (`mkqnximage ... --build`, or rebuild from the Toolkit)
and restart the VM. As a fallback, use the Toolkit's target file transfer
instead of `scp`.

## 6. First run: the single-file starter (build guide "First run on QNX")

In a **Windows Command Prompt**:

```bat
C:\Users\<you>\qnx800\qnxsdp-env.bat
cd C:\path\to\ChargeSentry\starter
q++ -Vgcc_ntox86_64 -std=c++17 chargesentry_starter.cpp -o chargesentry
scp chargesentry qnxuser@192.168.56.101:/data/home/qnxuser/
```

(The guide's `qcc -Vgcc_ntox86_64 -std=c11 chargesentry.c` is for the C
starter. For this C++ version use `q++`, or `qcc -Vgcc_ntox86_64_cxx`.)

On the QNX shell:

```sh
cd /data/home/qnxuser
chmod +x chargesentry
./chargesentry
```

Expected output: both bays start OFF and are re-armed at t=1. Bay 1 sends its
last sample at t=2 and turns OFF at t=5 while Bay 2 stays ON. Bay 1 reports
again at t=6 but stays OFF. It is ON again only after the re-arm at t=7.
(This output was checked with Linux g++. Confirm it on your QNX target.)

**If the build fails:** `q++` not recognised → `qnxsdp-env.bat` was not run in
*this same* window. Binary won't start → wrong architecture (x86_64 for the
VM, aarch64le for the Pi) or missing `chmod +x`. Record the exact command and
the first error message before changing the source.

## 7. Full system on the VirtualBox target (simulated hardware)

```bat
cd C:\path\to\ChargeSentry
build_qnx.bat x86_64
scp -r out\x86_64 qnxuser@192.168.56.101:/data/home/qnxuser/chargesentry
```

On QNX (two SSH sessions, or the console plus one SSH session):

```sh
cd /data/home/qnxuser/chargesentry
chmod +x cs_* chargesentry *.sh
./start_vbox_sim.sh          # uno_sim + isolator + supervisor(bay1_net, bay2_sim) + fake_esp32
./cs_ctl status              # wait ~3 s for samples first
./cs_ctl rearm all           # LEDs ON in /tmp/cs_uno_sim.log
./cs_ctl watch               # second shell: live table
tail -f /tmp/cs_uno_sim.log  # simulated LED1/LED2
./demo_faults.sh stop-bay1   # Bay 1 goes OFF after the stale window, Bay 2 stays ON
./demo_faults.sh resume-bay1 # stays OFF (latched) ...
./cs_ctl rearm 1             # ... until re-armed
./demo_faults.sh hot-bay2    # only Bay 2 trips, labelled SIMULATED
./demo_faults.sh freeze-ctl  # Uno (sim) releases both after 1000 ms
./demo_faults.sh resume-ctl  # outputs stay OFF until `cs_ctl rearm all`
./stop_all.sh
```

The automated version of the same checks: `./tests/acceptance_test.sh <bin dir>`.
It needs fractional `sleep`, which the toybox `sleep` in QNX 8 supports.
Otherwise run it on a Linux machine.

## 8. Why the real Uno is NOT passed through to the VM

You *can* attach the Uno to the VM (VirtualBox: Devices → USB → Arduino Uno).
For this project, connect the real Uno to the Pi instead, for three reasons:

* QNX SDP 8.0 known issue **3024848**: on x86 platforms some USB dongles may
  not be detected under specific build configurations.
* The generated VM image may not start `io-usb-otg` / `devc-serusb`.
* Timing through a USB passthrough layer says nothing about the Pi.

`cs_uno_sim` runs the **same** `UnoWatchdogCore.h` the Uno firmware runs, over
a FIFO link (`--serial fifo:/tmp/cs_uno`). That makes it the right stand-in
in the VM.

To test the **real ESP32** against the VM, give the VM a second network
adapter in VirtualBox (Settings → Network → Adapter 2 → **Bridged**), restart,
and put the bridged IP into `firmware/esp32_bay1/config.h`. Otherwise use
`cs_fake_esp32`.

## 9. Moving to the Raspberry Pi 4B

1. In Software Center download the **Raspberry Pi 4 Quick Start Target Image**
   for QNX 8.0, and extract the `.img`.
2. In **Raspberry Pi Imager** choose *Use custom*, select the image, **check
   the destination card carefully**, then write it. Writing erases the card.
3. Put the microSD in the Pi, connect Ethernet to the router, power it with the
   Pi 4 USB-C supply. Find its IP from the screen/serial console or the
   router's DHCP list. Give it a DHCP reservation, because the ESP32 sends to
   this address.
4. Build and copy:
   ```bat
   build_qnx.bat aarch64le
   scp -r out\aarch64le qnxuser@<pi-ip>:/data/home/qnxuser/chargesentry
   ```
   (Use the writable directory that your Quick Start image documents.)
5. Check the USB serial driver with the Uno plugged in:
   ```sh
   ls /dev/serusb*            # expect /dev/serusb1
   pidin ar | grep -i usb     # io-usb-otg and devc-serusb should be running
   devc-serusb &              # only if no /dev/serusb* exists (needs io-usb-otg)
   ```
6. Start it as root: `./start_pi.sh`, then `./cs_ctl rearm all`.
