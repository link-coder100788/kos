# KOS

A hobby operating system for 64-bit ARM (AArch64), written in Rust and run on QEMU's `virt` machine.

It boots on five cores into a graphical desktop with overlapping windows, a real keyboard and mouse, a terminal, networking with HTTPS and a web browser that renders HTML and images, a FAT file system on a virtual disk, one-voice sound (tones, tunes and WAV files, TempleOS style), C programs, a compiler for its own little language, K, that runs inside the kernel, and K-AI, a built-in assistant powered by a small neural network trained for KOS.

![Desktop](images/desktop.png)
KOS' Desktop

![Desktop with programs](images/programs.png)
Demo of the pre-installed programs

![Compiling with tcc](images/compile.png)
Compiling c programs with ported tcc

## Quick start

On macOS with [Homebrew](https://brew.sh):

```sh
brew install qemu lld                     # QEMU, plus the linker for C programs
curl https://sh.rustup.rs -sSf | sh       # Rust, if you don't have it
cargo install cargo-binutils              # provides rust-objcopy

git clone https://github.com/link-coder100788/vm_os.git
cd vm_os
make run-gui
```

The first build downloads the pinned nightly Rust toolchain (see `rust-toolchain.toml`) and creates `disk.img`. A QEMU window opens with the KOS desktop, and the same shell is also available in the terminal you ran `make` from.

On Linux, install `qemu-system-aarch64` (often in a `qemu-system-arm` package), `clang` and `lld`, then follow the same steps. `make run-gui` uses QEMU's GTK display there; pass `GUI=sdl` to use SDL instead.

**Quitting:** close the QEMU window, or press `Ctrl-A` then `X` in the terminal.

**KOS's own QEMU:** `make qemu` builds the QEMU vendored in `tools/qemu`, which adds a device that lets programs draw with the Mac's GPU, in OpenGL with GLSL or HLSL shaders (see [3D on the GPU](#3d-on-the-gpu)). It needs `brew install ninja cmake` too, and takes a few minutes the first time. Once it's built, `make run-gui` uses it.

### As a Mac app

**Download:** every push to `main` builds KOS.app on GitHub (`.github/workflows/app.yml`) and puts it in the [latest build](https://github.com/link-coder100788/kos/releases/tag/latest) pre-release; a pushed version tag (`git tag v0.2.0 && git push origin v0.2.0`) gets a release of its own. It's for Apple silicon Macs with macOS 15 or later. The app is signed ad hoc, not with an Apple Developer ID, so macOS blocks it the first time it's opened: unzip it and run `xattr -dr com.apple.quarantine KOS.app`, or try opening it once and then click Open Anyway in System Settings > Privacy & Security.

`make package` builds `build/KOS.app`: KOS, a fresh disk and KOS's own QEMU (built first if need be, with `kos-hlslc` for HLSL shaders) in one app you can double-click, or copy to `/Applications` (or to another Apple silicon Mac, which then needs neither Homebrew nor QEMU). QEMU comes with every library it needs that macOS doesn't have, all signed ad hoc; `QEMU_BIN=...` packages another QEMU instead (without the GPU device). `tools/package_app.py` does the work, and `tools/make_icon.py` draws the icon ("KOS" in the system's pixel font on the desktop's colors; `--png icon.png` writes just the picture).

The app keeps its disk and settings in `~/Library/Application Support/KOS/`, so what you do in KOS survives rebuilding the app. When a rebuilt app brings newer packages (new or updated programs), it upgrades your disk's packages in place with the `kos-pkg` inside it (see [Packages](#packages)), after copying the disk to `disk.img.old`: your files, accounts and settings stay. If the upgrade fails, the old disk is put back and `update.log` says why. `kos.conf` there holds the settings, read at each start: `ACCEL`, `SMP`, `MEM`, `DISPLAY_DEV`, `LOG`, `FULL_SCREEN=1`, and `FWD`, which by default forwards `localhost:2222` to KOS's port 22 for `sshd`. The serial console is in QEMU's View menu, and QEMU's own messages go to `qemu.log` there. Opening the app while KOS is running only says so, since both would need the same disk.

## Running

```sh
make run-gui    # the desktop in a QEMU window, plus the serial console in this terminal
make run        # serial console only, no display
make qemu       # build KOS's own QEMU (with GPU drawing for gl.h) into build/qemu/
make test       # run the in-kernel test suite; exits 0 if every test passed
make disk       # rebuild disk.img from scratch, from packages (discards changes made from inside KOS)
make update     # upgrade disk.img's packages in place, keeping everything else on it
make user       # just build the userspace programs into build/user/
make kai        # retrain K-AI and put the new model on disk.img (see "K-AI" below)
make            # just build build/kos.bin
make doc        # the kernel's API docs (rustdoc) in target/aarch64-unknown-none/doc/; OPEN=1 opens them
make clean
```

Options are passed as make variables:

| Variable   | Default           | Meaning                                                                  |
|------------|-------------------|--------------------------------------------------------------------------|
| `SMP`      | `5`               | CPU count. Core 0 runs the kernel's tasks, core 1 threads, core 2 async tasks, and cores 3-4 programs. Fewer cores works; whatever's missing runs on core 0. |
| `MEM`      | `2G`              | RAM: 2 GiB by default, the least a Raspberry Pi 5 has; up to `3G`. KOS reads how much it got from QEMU's device tree. |
| `ACCEL`    | `tcg`             | `hvf` runs KOS directly on an Apple silicon Mac's CPU (macOS's Hypervisor framework) instead of emulating it: many times faster. QEMU then gives it a GICv3 rather than a GICv2, which the kernel handles either way. Apple's CPUs have no `RNDR`, the instruction KOS seeds its random numbers from, so under `hvf` the seeds come from QEMU's virtio-rng device instead (`-device virtio-rng-device`, which reads macOS's own generator). Without either, HTTPS and setting passwords don't work. |
| `GUI`      | `cocoa` / `gtk`, zoom-to-fit | QEMU display backend for `run-gui`. Zoom-to-fit scales KOS to the window: resize it or go full screen. |
| `LOG`      | (empty)           | Log levels at boot, e.g. `LOG=debug` or `LOG="net=trace,console=debug"`. See [Logging](#logging-and-debugging). |
| `FEATURES` | (empty)           | Kernel cargo features: `test` (in-kernel test suite), `restart_secondary` (restart a core that panics). |
| `DISK`     | `disk.img`        | Disk image to attach.                                                    |
| `QEMU_BIN` | `build/qemu/qemu-system-aarch64` if built, else `qemu-system-aarch64` | The QEMU to run. `run-gui` and `debug` add KOS's GPU device (`-device kos-gl-device`) when it's KOS's own. |
| `UTC_OFFSET` | this computer's (`date +%z`) | Time zone for the taskbar clock, e.g. `+0100`. The clock chip itself runs in UTC. |
| `AUDIO`    | `coreaudio` / `pa` | QEMU audio backend for the sound device: your speakers on macOS / Linux. `AUDIO=none` for silence, `AUDIO="wav,path=out.wav"` to record. `make test` always records to `build/test.wav`. |
| `FWD`      | (empty)           | Ports on your computer passed through to KOS, as QEMU `hostfwd` rules separated by spaces: `FWD="tcp::8080-:80"` makes your computer's `localhost:8080` reach KOS's port 80. |

### With Quicksilver

`./quicksilver.sh` runs the common `make` commands from menus, so you don't have to remember them. Pick a number at each prompt:

| Menu | Option | Runs |
|---|---|---|
| Run | Run / Run with GUI | `make run` / `make run-gui` |
| | Run recommended / Run with GUI recommended | the same, with `ACCEL=hvf LOG="warn,console=warn" FWD="tcp::2222-:22"`: fast, quiet, and ssh on `localhost:2222` |
| Build | Kernel | `make` |
| | Pi | `make sdcard` |
| | OTP / OpenJDK | `make otp` / `make openjdk` |
| | Qemu | `make qemu` |
| | Disk | `make disk` (a fresh disk.img: discards changes made inside KOS) |
| | Update | `make update` (upgrades disk.img's packages, keeps everything else) |
| | Web | `make web-serve` (needs `make qemu-web` once first) |
| Clean | | `make clean`, after asking: it deletes `build/`, including OTP, OpenJDK and QEMU |
| Stats | | lines of code in KOS's own sources, with [tokei](https://github.com/XAMPPRocky/tokei) (`cargo install tokei`) |

Build OTP and OpenJDK before Disk or Update if you want Erlang and Java on the disk. Arguments are passed straight to make, so `./quicksilver.sh test` is `make test`. It works from any folder.

### In a web browser

KOS also runs in a browser tab, on QEMU compiled to WebAssembly:

```sh
make qemu-web    # once: Emscripten, its libraries and QEMU for the web (long; log in build/qemu-web/build.log)
make web-serve   # puts build/web together and serves it on http://127.0.0.1:8080/
```

`tools/web/build-qemu.sh` builds the same QEMU as `make qemu` (`tools/qemu`), for Emscripten, natively on the Mac without Docker. It adds two things to that tree: the wasm64 TCG backend, a JIT that turns guest code into WebAssembly (Kohei Tokunaga's patch series, not yet in upstream QEMU), and `-display web` (`ui/web.c`), which shows the guest's screen in a `<canvas>` and takes the page's mouse and keyboard.

`make web` builds the kernel with the `web` feature (cheap password hashing, since Argon2id's usual cost takes minutes in WebAssembly), makes a 64 MiB disk without OTP, and creates its accounts ahead of time (`tools/web/provision.py`: `guest`/`guest`, and root with `WEB_ROOT_PASSWORD`, default `kos`). Afterwards `build/kos.bin` is the web kernel, so run `make kos` before `make run`. The page (`tools/web/index.html`, `kos-web.js`) downloads about 100 MB, boots in around 15 seconds, and is much slower than QEMU on the Mac. There's no network (`-nic none`: QEMU's user-mode network hangs its startup in WebAssembly), no sound and no kos-gl. QEMU's threads need the page to be cross-origin isolated: `serve.py` sends the headers, and on hosts that can't, `sw.js` (a service worker) adds them.

### On a Raspberry Pi 5

KOS also runs on a real Raspberry Pi 5 (any model with 2 GB of RAM or more). For now that means the serial console, the desktop on HDMI, KOS's disk on the SD card, USB keyboards and mice plugged straight into the Pi's USB ports (not through a hub), and wired Ethernet. There's no wifi, sound or GPU drawing yet.

```sh
make sdcard     # build/kos-sd.img: a whole SD card (boot files + a fresh KOS disk)
make pi         # just KOS for the Pi: build/kos-pi5.img
```

1. Flash `build/kos-sd.img` with Raspberry Pi Imager (Choose OS > Use custom) or `dd`. This erases the card.
2. Wire a 3.3 V USB-serial adapter to the GPIO header: its RX to pin 8 (GPIO 14, the Pi's TX), its TX to pin 10 (GPIO 15), and GND to pin 6. For a Flipper Zero's USB-UART bridge, that's Flipper pin 13 (TX) to Pi pin 10, Flipper pin 14 (RX) to Pi pin 8, and GND to GND.
3. Open the serial port at 115200 baud, e.g. `screen /dev/tty.usbmodem* 115200`, then power the Pi on. The kernel shell runs there, including the first-boot account setup.

To use the 3-pin debug connector between the HDMI ports instead, build with `make sdcard PI_UART=debug`. That UART also shows the firmware's own boot messages.

#### Debugging without a serial cable

The green ACT LED blinks to show how far the kernel got (`drivers/led.rs`):

| LED | Meaning |
|---|---|
| 1 blink | the kernel started |
| 2 blinks | early init done |
| 3 blinks | middle init done |
| stays on | late init done; the desktop should be up |
| 5 blinks, repeating | kernel panic |

The firmware also blinks the LED while it loads files, so the first blinks after power-on may be its own. The LED is pin 9 of the BCM2712's always-on GPIO block (`gio_aon`, physical `0x10_7d51_7c00`), wired active-low.

The card has two partitions:
- a FAT boot partition holding `config.txt` (from `tools/pi5/`), `kos-pi5.img` and the Pi 5's device tree, which `make sdcard` downloads from Raspberry Pi's firmware releases and checks against a hash;
- KOS's disk, partition type `0xDA`.

KOS only uses a disk's partition of type `0xDA` and never formats anything else, so the boot files are safe.

How KOS gets the hardware going:
- The firmware loads KOS at `0x80000` and starts it at EL2. The bootloader drops to EL1.
- KOS uses RAM from 1 GiB to 2 GiB and leaves the first GiB to the firmware.
- The screen is a framebuffer the firmware hands out through its mailbox (`drivers/mailbox.rs`).
- The SD card is picked up where the firmware left it (`drivers/sdhci.rs`).
- Ethernet is RP1's Cadence GEM with a Broadcom BCM54213PE PHY (`drivers/gem.rs`). It's polled every 2 ms, since RP1's interrupts only arrive through PCIe MSI-X. The MAC address comes from the firmware.

`make pi` and `make kos` share `build/kernel.bin`, so each rebuilds it after the other.

#### Ethernet

Plug the Pi into a network with a DHCP server (any home router). `net` at the console shows the link and the address it got, and then everything in "The network" below works as under QEMU, including `ssh` into the Pi. The boot log shows how far it got:

| Log line | Meaning |
|---|---|
| `rp1: clock eth ...` | whether the firmware left the MAC's 125 MHz RGMII clock running |
| `eth0: GEM MID ...` | the MAC answered |
| `eth0: PHY at MDIO address 1, id 0x600d84a2` | the PHY answered |
| `eth0: link up, 1000 Mb/s full duplex` | the cable is plugged in and autonegotiation finished |
| `DHCP: address ...` | frames go both ways |

If the link comes up but DHCP never answers, `stats` shows whether frames are sent and received.

#### Power

`power` at the console shows the SoC temperature, the CPU clock and its range, and whether the firmware is throttling (under-voltage, clock capped, too hot), now and since boot. It asks the firmware through the mailbox (`power_status` in `drivers/mailbox.rs`).

A "clock governor" kernel task sets the CPU clock every 100 ms from the `power.cpu` setting. `ondemand` (the default) goes to full speed as soon as any core is more than 70% busy, and steps down a quarter of the range at a time once all of them are under 30%. `performance` stays at the fastest clock and `powersave` at the slowest. The firmware sets the voltage to match. The four cores share one clock, so the busiest core decides.

Idle cores also stop ticking (see "How it works"), which saves the most power.

## Using KOS

### The desktop

KOS boots into a desktop (1024x768 unless the settings say otherwise) with a Terminal open.

- Click **KOS** in the taskbar for the menu: **Terminal**, **Browser**, **Programs**, **Task Manager**, **Paint**, **K-AI**, **Settings**, **About KOS**.
- Windows overlap: click one to raise it, drag it by the title bar, close it with the red box (or Alt+F4). The title bar's other buttons, right to left: maximize (resizable windows), minimize (the line at the bottom: the window hides, leaving its taskbar button), and shade (rolls the window up to just its title bar; click it again, or the window's taskbar button, to unroll it). A taskbar button brings its window to the front, or minimizes it if it's in front already; a minimized window's is greyed. Most windows (Terminal, Browser, Task Manager, Programs, Paint, images and videos) resize: drag any edge or corner, or maximize with its button or by double-clicking the title bar. Dragging a maximized window by its title bar brings it back to its old size.
- **Alt+Tab** (or Cmd+Tab, where the Mac lets it through, and Option+Tab on a Mac keyboard) switches windows: hold Alt and press Tab to step through them, most recently used first (Shift+Tab goes back, Esc cancels), and let go of Alt to bring that one to the front, minimized or not. Cmd+M minimizes the focused window.
- **Copy and paste** go through one clipboard for the whole desktop. In text boxes (the Browser's address bar and forms, Settings, K-AI) Ctrl+C copies the box's text (K-AI's last answer if its box is empty) and Ctrl+V pastes; the Login window takes pastes only. In the Terminal, drag to select text, then Ctrl+Shift+C copies it and Ctrl+Shift+V or the middle button pastes it as if typed (plain Ctrl+C is still ^C). Cmd+C and Cmd+V (the Meta key) do the same everywhere, when QEMU passes the key through to KOS rather than keeping it for its own menus. Programs share it too: `edit`'s copies paste elsewhere, `clip` reads and writes it from the shell, and C programs have `clipboard_get` / `clipboard_set` (`sys.h`).
- **Notifications** pop up in the top right for a few seconds (an urgent one stays until clicked; a click puts any away): when a program crashes, or when a program sends one (`notify` in `sys.h`, or `notify "Build done" "all tests passed"` in the shell). The bell left of the clock counts the ones that came since you last looked; click it for the last 30, and Clear to empty the list. The `notifications` setting makes them quiet or keeps them off the screen.
- The keyboard goes to the focused window.
- **Programs** lists the programs on the disk; click one to run it. Its output appears in the Terminal.
- **Task Manager** lists every task: programs first, with how they were started, their CPU use over the last second and their heap, then the kernel's own tasks. A line under the title shows the GPU (with KOS's QEMU): open GL contexts, frames per second and how busy it is. Select a program and click **End task** (or press Delete) to kill it; its windows close with it.
- **Browser** renders HTML pages with [lighthouse](kernel/crates/lighthouse), a small HTML/CSS engine, including PNG, JPEG and BMP images. Click links to follow them (the status line shows where they go), and use **<** / **>** for back and forward. Form fields take clicks and typing, and Enter or a submit button sends the form (GET only). **Source** or Ctrl+U shows the raw response, and Ctrl+L goes to the address bar. Scroll with the wheel, arrow keys, Page Up/Down or Home/End. Both `http://` and `https://` work; https uses TLS 1.3 and checks the server's certificate chain against the root certificates in `/.kos/certs` (the `ca-certificates` package), which needs the clock to be right: a page whose certificate fails says why. There's no JavaScript, so sites that need it (like Google search) won't work.
- **About KOS** shows live uptime, cores, memory use and how idle the CPU is.
- **Settings** changes KOS's global settings (see below).
- `open picture.png` in the shell opens a PNG, JPEG or BMP image in a window. Images bigger than the window scroll with the wheel, arrow keys, Page Up/Down and Home/End, or by dragging.

The mouse and keyboard are virtio-input devices. The mouse is an absolute tablet, so the pointer just follows your cursor over the QEMU window. `USB=1` adds a USB controller (xHCI) with a USB keyboard and mouse too, driven by the same USB driver as on the Pi; that mouse is relative, so QEMU grabs the pointer when you click in the window (Ctrl+Alt+G lets go).

### Settings

KOS has one set of settings for the whole computer, not one per user, and anyone logged in can change them. Open **Settings** in the KOS menu and click a setting's arrows (or select it with Up/Down and press Left/Right). For a text setting, click its box, type, and press Enter. At the console, `settings` lists them all, `settings <name>` explains one, `settings <name> <value>` changes it, and `settings reset [name]` puts one (or all of them) back. A change is saved and takes effect straight away; nothing needs a restart.

| Setting | What it does |
| --- | --- |
| `display.resolution` | The screen size: 800x600 to 1920x1200 (default 1024x768). Windows that no longer fit shrink and move onto the screen. |
| `desktop.wallpaper` | dusk, ocean, forest, sunset or graphite |
| `desktop.logo` | The big KOS on the desktop, on or off |
| `font.ui` | The desktop's font, for window titles, menus, buttons and the Browser: a font in `/.kos/fonts` (default `DejaVuSans`), or `classic`, the original 8x8 bitmap font |
| `font.mono` | The Terminal's font: a fixed-width one (default `DejaVuSansMono`), or `classic` |
| `font.terminal_size` | The Terminal font's size, 9 to 28 pixels (default 13): the window keeps its size and fits more or fewer characters |
| `notifications` | `on` (pop up with a sound), `quiet` (pop up silently) or `off` (only in the bell's list) |
| `clock.format`, `clock.seconds`, `clock.date` | The taskbar clock: 24h or 12h, with or without seconds and the date |
| `clock.utc_offset` | The time zone, like `+01:00`; `auto` takes the host's |
| `mouse.double_click` | How fast (ms) a double click on a title bar has to be to maximize |
| `sound.volume` | 0 to 100 (%), for everything KOS plays |
| `system.hostname` | The computer's name, in the console prompt and `uname` |
| `browser.home` | A URL the Browser opens with (empty: its own start page) |
| `net.dns` | `dhcp`, or up to 4 IPv4 DNS servers |
| `power.cpu` | Raspberry Pi only: `ondemand`, `performance` or `powersave` (see Power) |

Fonts are TrueType or OpenType files in `/.kos/fonts`: KOS comes with DejaVu Sans, Sans Bold, Sans Mono and Serif (the `fonts` package, under DejaVu's free licence, `DejaVu-LICENSE.txt` there), and any `.ttf` or `.otf` copied into the folder (as root, e.g. with `kos-mkdisk --put` or `curl`) shows up in the font settings by its file name. They're drawn anti-aliased by [fontdue](https://github.com/mooman219/fontdue) (`kernel/src/ui/font.rs`), each glyph rasterized once per size and cached. The desktop font is sized to fit the layouts made for the 8x8 font (13 pixels for normal text), so every window works with any font; text beyond ASCII (accents, Greek, Cyrillic, arrows, box drawing...) shows wherever the font has it. A font that won't load falls back to `classic`, with a warning in the log.

They're kept in `/.kos/settings` as `name = value` lines. Root can edit the file and then run `settings reload`. Adding a setting means adding an entry to `ALL` in `kernel/src/settings.rs` and reading it with `settings::get` wherever it applies.

### The shell

The shell runs on the serial console and in the Terminal window at the same time; type in either. Ctrl+C ends the program started with `run`, or at the prompt throws away the line you're typing; Ctrl+D on an empty line ends a program's typed input. A program can change that with termios (`tcsetattr`): turn off echo for a password, or read raw, getting each key as it's typed (arrow keys as VT100 escape sequences) and Ctrl+C as a byte if it turns off `ISIG`. The shell puts the console back to normal when the program ends. The Terminal window is a real terminal to such programs, as xterm would be: it follows the ANSI escape codes they draw with (moving the cursor anywhere on the screen, erasing, inserting and deleting characters and lines, colours and reverse video, hiding the cursor, and the alternate screen, which goes away when the program ends and gives back what was there), and its size is the window's (`TIOCGWINSZ`; resizing it sends SIGWINCH). So `erl` and `iex` have line editing and history, and full-screen programs like `vi` work. Output is UTF-8: characters beyond ASCII show in the Terminal font (a column each), or as `?` in the classic one. `keys` shows what each key sends.

Programs also get terminals of their own: a pseudo-terminal (`kernel/src/pty.rs`, `openpty`/`forkpty` in the libc) is a pair of descriptors, where what's written to the master is typed into the slave, through the same line discipline as the console's (echo, erase, `^W`, `^U`, `^D`, `^V`, and termios to change it), and what the slave writes comes out of the master. Processes have groups and sessions as on Unix: a program joins its starter's (the shell and desktop start each in new ones), a session leader takes a pty as its controlling terminal (`login_tty`), and `^C` / `^\` there send SIGINT / SIGQUIT to its foreground group. Closing the master hangs up: everything in the session gets SIGHUP. sshd gives each session one.

Programs from `/bin` (by name, by path or after `run`) can be joined and sent to files: `ls /bin | grep sh`, `grep KOS notes.txt | wc > count.txt`, `cat < notes.txt`, `>>` to add to a file, `2> file` for errors and `2>&1` to send them with the output. The shell's own commands below can't be in a pipeline, and a line starting with one of them is left alone, so `play O4 C > D` still plays.

| Command | What it does |
|---------|--------------|
| `help` | List commands |
| `cd <path>` | Change folder |
| `ls [-a] [-l] [path]`, `cat [file]...`, `mkdir`, `rm` | Files: programs in `/bin`, so they work in pipelines (`cat` with no file reads its input). `ls -l` shows what others may do (`r`, `w`), the owner and the size |
| `su [name]`, `exit`, `logout`, `whoami` | Act as someone else (root by default) until `exit`; log out; who you are (see [Users](#users)) |
| `passwd [name]`, `useradd <name>`, `userdel <name>` | Change a password (yours, or anyone's as root); add or remove an account (root) |
| `chmod <+\|-><r\|w\|rw> <path>...`, `chown <user> <path>...` | Let others read or write a file or folder, or not (its owner or root); give it away (root) |
| `encode [in [out]]`, `decode [in [out]]` | To and from base64 (as programs are kept on the disk, `.elf.b64`); stdin and stdout without files |
| `write <path> <text>` | Create a file |
| `run <path>.elf.b64` | Run a program; the shell waits until it ends, and it gets the console. Ctrl+C ends it. A bare name (`run grep ...`) is looked up in `/bin` and `/programs`, as `<name>.elf.b64` or a plain `<name>.elf` |
| `bg <path>.elf.b64` | Run a program in the background: no input, output thrown away. Names are looked up as for `run`: `bg sshd` |
| `kill <id>...` | End programs (ids are in `ps` and the Task Manager) |
| `open <file>` | Show a PNG, JPEG or BMP image in a window, play an MP4 video, or play a WAV sound |
| `k build <file.k>`, `k run out.kbin` | Compile and run a K program |
| `net` | Network address, gateway and DNS server |
| `ping <host>` | Send one ICMP echo |
| `dns <host or url>` | Look up a host's IPv4 address (`dns example.com`, `dns https://example.com/page`) |
| `fetch <url>` | HTTP GET; print the response |
| `browse [url]` | Open a Browser window |
| `kai <request>` | Ask K-AI, e.g. `kai what's running?` (see below) |
| `beep`, `snd <hz>`, `play <notes or file.wav>` | Sound: a beep, a steady tone (`snd 0` or `snd off` stops it), a tune or a WAV file (see [Sound](#sound)) |
| `ps` | Tasks, the core each runs on, their share of its time, which are programs, and how idle each core is (`ps \| grep sshd`) |
| `heap_remain`, `heap_test` | Kernel heap usage / stress test (root) |
| `mmu [addr]` | Free page frames; how an address translates (root) |
| `dump` | Print the CPU registers (root) |

The userspace programs are in `/programs` (the Programs window lists them), and typing a program's name runs it, like a command. Try `helloc` (prints, then echoes a line you type), `ui_demo` (opens a window with buttons) or `sound_demo` (a siren and a tune), or `run /programs/helloc.elf.b64` in full.

### K-AI

K-AI is KOS's assistant. Ask it things in your own words with `kai`:

```
kos:/> kai how much mem is left
K-AI: The kernel heap has 107.0 MiB free of 121.5 MiB (11% used).
kos:/> kai can you ping 10.0.2.2
K-AI: 10.0.2.2 replied in 3 ms.
kos:/> kai i dont need files/junk.txt anymore, remove it
K-AI: Delete the file /files/junk.txt? This can't be undone. (yes/no)
yes/no> y
K-AI: Deleted /files/junk.txt.
```

It can tell you the time, say what's running, how much memory is free, how long KOS has been up and whether the network is connected; ping a host; open a website in the Browser; list files; and delete a file. `kai` on its own lists this, and `kai --debug <request>` shows what it understood without doing anything.

Under the hood, a small neural network (a 1.45M-parameter transformer) reads your request and picks an *intent*, such as `ping`, and its *details*, such as the host. KOS then does it with its own functions, so the answers are live system data, never made up. When the model isn't sure, K-AI asks you to rephrase instead of guessing. Dangerous actions (deleting) need the model to be very sure, check the file exists, and only go ahead when you answer `y` or `yes`.

The model is trained on your computer, not in KOS. `tools/assistant/README.md` explains the training data, the tests and the accuracy report.

```sh
make kai-setup     # once: a Python venv with PyTorch
make kai-train     # generate data, train, export disk/kai/kai.kosm, and check KOS's copy matches PyTorch
make kai-upload    # put the model on disk.img, keeping files you wrote from inside KOS
make kai           # kai-train, then kai-upload
```

### The network

QEMU gives KOS a virtual Ethernet card and routes its traffic through your computer's connection (wifi or wired), so KOS can reach the internet. KOS configures itself with DHCP: it gets `10.0.2.15`, and your computer is reachable from inside KOS as `10.0.2.2`. To serve your own files to the Browser, run a web server on your computer, for example `python3 -m http.server 8000` in a folder, then open `http://10.0.2.2:8000/` in KOS.

The other way round, KOS can listen for connections, but QEMU only lets them in on ports you forward. Start KOS with, say, `make run-gui FWD="tcp::9000-:9000"`, run `nc -l 9000` in KOS, and `nc localhost 9000` on your computer: lines typed on either side show up on the other.

Programs in KOS can also talk to each other over the network: `127.0.0.1` (or `localhost`), and KOS's own address, go through a loopback interface (`lo`) inside KOS and never reach QEMU, so no forwarding is needed. Run `nc -l 9000` in one Terminal and `nc 127.0.0.1 9000` in another. The loopback works even with no network card.

To log in to KOS from your computer, start the server as root (`su`, then `bg sshd`), and forward a port to it: `make run-gui FWD="tcp::2222-:22"`, then `ssh -p 2222 alice@localhost` with your KOS account's name and password (see [System commands](#system-commands)).

### Sound

KOS has one voice, like a PC speaker (or TempleOS's `Snd`): it plays one sound at a time, and starting a new one cuts off whatever was playing. A sound is a steady square-wave tone (`snd 440`, until `snd 0`), a short `beep`, a WAV file (`play sounds/chime.wav`, or `open` it), or a tune:

```
kos:/> play T140 O4 C D E F G2 > C1
```

Tunes are written in a small music notation, like the old BASIC `PLAY`. Spaces and case don't matter.

| Notation | Meaning |
|---|---|
| `C D E F G A B` | A note. `#` or `+` after it makes it sharp, `-` flat (`F#`, `B-`) |
| a length after a note | `1` whole, `2` half, `4` quarter (the default), `8`, `16`, `32`; a `.` makes it half as long again (`C4.`) |
| `R` or `P` | A rest, with a length like a note's |
| `O0`–`O8` | The octave (4 to start, where A is 440 Hz); `<` / `>` go one down / up |
| `T32`–`T255` | Tempo, in quarter notes a minute (120 to start) |
| `L1`–`L64` | The default length for notes without one |

WAV files can be uncompressed PCM at 8, 16 or 24 bits, mono, stereo or more channels, at any rate from 8 to 192 kHz, up to three minutes long. They're mixed down to mono and converted to 48 kHz when they start. Compressed WAVs (ADPCM, float) are refused with a message saying so. `/sounds/chime.wav` on the disk is a short chime to try.

Programs get the same with `snd`, `beep`, `play` and `play_file` in C (`sys.h`) and `kernel.snd`, `kernel.beep`, `kernel.play` and `kernel.play_file` in K. For a program, `play`, `play_file` and `beep` wait until their sound is over, and anything a program is playing stops when it ends (or crashes, or is killed), so a stuck tone can't outlive it. The desktop plays a beep when a program prints a BEL (`\a`) and a low bonk when a program crashes, but only when nothing else is playing.

Underneath, `kernel/src/drivers/virtio/snd.rs` drives QEMU's virtio-sound device (16-bit, 48 kHz, in 10 ms periods), and the `sound` task (`kernel/src/sound/`) keeps it fed, generating the square wave with a 2 ms fade at each start and stop so notes don't click.

### Users

KOS has user accounts, and nothing runs until someone logs in: in the desktop's Login window, or on the console (the serial port). They share one session, so logging in on either logs in both. The first boot of a new disk sets up two accounts instead, in the Terminal: `root`, who can do anything, and yours. Passwords are hashed with Argon2id. Your files go in `/home/<name>` (root's in `/root`), which only you can see into.

The shell, the desktop and K-AI act as whoever is logged in, and a program acts as whoever started it: it can read and write only what they can, and only they (or root) can end it. `su [name]` acts as someone else until `exit`. `logout` in the shell, or **Log out** in the KOS menu, ends every program (but servers root started with `bg`, like `sshd`, and what they started), closes the desktop's windows and asks again. Kernel debugging commands (`log`, `dmesg`, `mmu`, `heap_test`, ...) are root's.

Permissions are simpler than Unix's: no groups and no execute bit. Each file and folder has an owner, who may always read and write it, and two flags for everyone else: `r`, others may read it (a folder: look inside), and `w`, others may write it (a folder: add and remove things in it). Something without its own setting has its folder's, so `chmod -rw ~/diary` makes everything in it private, and a private folder hides all that's inside. What you make in a folder that isn't yours is yours, readable if the folder is, not writable by others. Everything outside the home folders is root's and readable by everyone.

Accounts and permissions live in `/.kos/` (KOS's `/etc`, and only root can read the two files): `/.kos/users` has a line per account, `name:uid:home:<Argon2id PHC string>`, and `/.kos/perms` a line per setting, `uid flags path` (e.g. `1000 -- /home/alice`). Paths are lower-case there, as FAT ignores case. Forgot root's password? Delete `.kos/users` from `disk.img` on the Mac (or `make disk` for a fresh one) and the next boot sets KOS up again.

### The disk

`disk.img` is a FAT image attached as a virtio-blk device. Everything on a fresh one comes in packages (see [Packages](#packages)): `make disk` makes an empty image with `tools/mkdisk` and installs every package into it. Between them, the packages have:

- everything in `disk/` (K sources in `k/`, sounds in `sounds/`, images in `images/`, sample files);
- the dynamic linker and the C library, as `/.kos/lib/ld.so` and `/.kos/lib/libc.dylib` (see [Libraries and dynamic linking](#libraries-and-dynamic-linking));
- every program in `userspace/prog/`, as `programs/<name>.elf.b64` (and the libraries in `userspace/prog/lib/`, as `programs/lib/lib<name>.dylib`);
- every system command in `userspace/cmd/`, as `bin/<name>.elf.b64` (an Elixir or Gleam one as `bin/<name>.beams`);
- every Swift program in `userspace/swift/`, as `bin/<name>.elf.b64`, with the swift.org toolchain;
- every game in `games/`, as `games/<name>.elf`;
- `tcc`, as `bin/tcc.elf.b64`, with the libc's headers in `/.kos/include` and its libraries in `/.kos/lib/tcc` (it links programs with `/.kos/lib/libc.dylib` unless `-static`); and
- after `make otp`, Erlang (and Elixir) in `/otp`, with `bin/erl.elf` (and `elixir.elf`, `iex.elf`).
- after `make openjdk`, Java in `/jdk`, with `bin/java.elf` and `bin/javac.elf`.

`make run` / `make run-gui` create it if it's missing but never overwrite it, so files you write from inside KOS persist until the next `make disk`. To get new or changed programs onto the disk you have without losing anything, run `make update` (with KOS not running), or `pkg upgrade` inside KOS.

### Packages

Software on KOS comes in packages, which `pkg` installs, removes and upgrades on a running system. A package is a `.kpkg` file, a gzip'd tar with a `.PKGINFO` (its name, version, description, the packages it needs, and its configuration files). Packages come from repositories: a repository is a folder of `.kpkg` files with an `index` that lists each one with its SHA-256, and `index.sig`, the index's Ed25519 signature. `pkg` only believes an index signed by a key in `/.kos/pkg/keys`, and only installs a package whose SHA-256 is the one the signed index gives, so a download that was tampered with or cut short is refused.

```
pkg list [-i | -u]       what's available (-i installed, -u upgradable)
pkg search <text>        packages whose name or description has text
pkg info <name>          version, size, what it needs and what needs it
pkg files <name>         what an installed package put on the disk
pkg owner <path>         which package a file is from (pkg owner ls works)
pkg verify [name]...     check installed files against their SHA-256s
sudo pkg update          fetch each repository's index
sudo pkg install lua     install a package and what it needs (or a .kpkg file)
sudo pkg remove lua      remove one (-f: even if something needs it)
sudo pkg upgrade         install every newer version, and new required packages
```

Repositories are listed in `/.kos/pkg/sources`, a URL (`http://` or `https://`) or a folder per line; the Makefile's `PKG_SOURCES` says which a new disk gets. There are two kinds:

- **This computer's:** `make repo-serve` serves the packages you built (`build/repo`) on port 8090, which KOS under QEMU reaches as `http://10.0.2.2:8090`, the default source for disks you build. On a Pi, put the Mac's address there and run `make repo-serve REPO_BIND=0.0.0.0`.
- **KOS's, on GitHub Pages:** every push to `main` builds the packages and publishes them at `https://link-coder100788.github.io/kos/packages` (`.github/workflows/web.yml`), signed with the `KOS_PKG_KEY` secret, whose public half is `tools/pkg/keys/github.pub`. The Mac app's disks (and anything built with `PKG_SOURCES=` that URL) get their updates from there. It has no Erlang or Java: CI doesn't build them.

Every disk trusts the key it was built with and GitHub's (`tools/pkg/keys/*.pub` go in `/.kos/pkg/keys`). `pkg` fetches `http://` with a connection of its own, streaming to the disk (any size), and `https://` through the kernel's client, which stops at 4 MiB, so a bigger file comes in 2 MiB `Range` requests.

What's installed is recorded in `/.kos/pkg/installed/<name>`: the package's info and every file it put on the disk with its SHA-256. That's how `pkg remove` knows what to delete, `pkg upgrade` what a new version dropped, and `pkg verify` which files were changed or damaged (`pkg install <name>` puts them back). A configuration file (like `/.kos/pkg/sources`) you changed is kept on upgrade, with the package's new one next to it as `<file>.new`, and kept on removal. A file that moves from one package to another changes owner. `required` packages (the C library, zlib, `pkg`, `sh`, the commands in `/bin`, the certificates and K-AI) are on every system: `pkg upgrade` installs one that's new, and `pkg remove` won't remove one without `-f`.

Packages are built on the Mac by `tools/pkg` (`kos-pkg`). `tools/pkg/packages.spec` says which package each file `make` lays out for the disk goes in; every file must be in one, so a new program needs its package (`bin/*.elf.b64` already catches new commands). `make packages` builds them all into `build/repo`, signs the index with the key in `~/.config/kos/repo.key` (`PKG_KEY`; made the first time, and its public half goes in the `pkg` package), and gives each package the spec's version plus a hash of its contents, so the version changes exactly when they do and an unchanged package is never reinstalled. `kos-pkg` also installs and upgrades packages in a disk image directly, without KOS running: that's what `make disk` and `make update` do, and the Mac app on an update. A disk from before packages is adopted the first time: every package it has files of is installed over them, and recorded.

The kernel isn't a package: QEMU loads it from `build/kos.bin`, the Mac app from inside itself, and the Pi from its SD card's boot partition, which KOS doesn't write to.

## Logging and debugging

Every subsystem logs through the `log` crate, tagged with its module: `scheduler`, `syscall`, `net`, `mm::frame`, `drivers::virtio::blk`, `ui::wm`, and so on. Each line looks like:

```
[    9.579 c0 net      ] INFO  net: GET http://example.com/ -> 200 OK (577 bytes, 1076 ms)
   uptime  core task     level module: message        (task is "irq" inside an interrupt handler)
```

- **What gets recorded** is set per module: a default level plus overrides. An override covers the module and everything inside it (`net` covers `net::http`). Levels: `off`, `error`, `warn`, `info`, `debug`, `trace`.
- **Everything recorded** goes into a ring buffer of the last 1024 records, whether or not it was printed.
- **What gets printed** is a separate `console` level, `info` by default. So you can record at `trace` quietly and look later.
- **On a kernel panic or fault,** the last 40 records are printed automatically.

Set levels at boot (no rebuild needed), or live from the shell:

```sh
make run-gui LOG="net=debug,console=debug"   # watch every network request live
make run LOG=trace                            # record everything; print only info and up
```

| Shell command | What it does |
|---------------|--------------|
| `log` | Show the current levels |
| `log net trace` | Set one module's level (`log console debug` sets what's printed) |
| `log debug` / `log off` | Set the default level |
| `log net=trace,syscall=trace` | Several at once, same syntax as `LOG` |
| `log reset` | Back to the defaults |
| `dmesg [count] [text]` | Show recent records, optionally only those mentioning `text` (e.g. `dmesg 20 tcp`) |
| `stats` | Counters: interrupts by device, syscalls, context switches, disk and network I/O, frames rendered |
| `ps` | Tasks and their states |

`make test` runs the in-kernel test suite: unit tests at boot (the K compiler, the heaps), then, once the scheduler is up, tests that run tiny programs in user mode and check that they exit, get killed for touching kernel memory or overflowing their stack, can't see each other's memory, and can be killed. The kernel prints `test result: ok. N passed` (or `FAILED`) and powers off; the log is in `build/test.log`. Tests live in `kernel/src/test/` and next to the code they test.

Useful modules to trace: `scheduler` (task switches, blocking, waking), `syscall` (every program syscall with its arguments and result), `net` (DHCP, DNS, TCP, UDP, HTTP), `drivers::virtio::net` (every packet), `filesys` (every file request and how long it took), `drivers::virtio::blk` (every disk sector), `mm::allocator` and `mm::frame` (every allocation), `arch::gic` (every interrupt), `ui::wm` (windows, focus, each frame's redraw time), `loader` (ELF segments), `smoltcp` (the TCP/IP stack itself).

### With lldb

`make debug` runs KOS like `make run-gui`, with QEMU's debug server on port 1234 (`DEBUG_PORT`; add `WAIT=1` to hold every core at the first instruction, for debugging boot). In another terminal, `make lldb` attaches and stops KOS. Each core is an lldb thread (thread 1 is core 0), and the kernel has full debug info, so lldb's own commands work as usual: `bt`, `frame variable`, `breakpoint set -n syscall_uname`, `step`, `c`. Apple's lldb has no Rust language plugin (no lldb does any more), so `kos.py` loads the Rust toolchain's own formatters, the ones `rust-lldb` uses: `String`, `Vec`, `Option`, enums and structs show readably (`job = {path:"/bin/uname.elf.b64", args:"-a", console:Foreground}`). lldb still prints a one-time warning about the missing plugin, and `expr` can't parse Rust, so use `frame variable job.path` rather than `p job.path`. The kernel is optimized, so some variables show as unavailable, especially in inlined functions; going up a frame often finds them.

`tools/lldb/kos.py` (loaded by `make lldb`) adds:

| Command | What it does |
|---------|--------------|
| `kos tasks` | Every task: id, core, name, running or stopped, and where it is (function, file:line) |
| `kos bt <id>` | A task's backtrace, including a blocked one, which lldb can't see on its own (its registers are in the frame the scheduler saved) |
| `kos prog <name>` | Loads a C program's symbols from `build/user` at its load address, for breakpoints in it, source and variables (`kos prog ksh`, then `b render`) |

```
(lldb) kos bt 8
task 8 'ksh', stopped, in the kernel:
  #0  kos_kernel::scheduler::yield_now+52 at mod.rs:591
  #1  kos_kernel::scheduler::wait::sleep_ms+644
  #2  kos_kernel::syscall::dispatch_syscall+1024
  #3  rust_sync_handler+308 at mod.rs:54
```

The scheduler keeps the table these read, `KOS_DEBUG_TASKS`, in `kernel/src/scheduler/mod.rs`. Programs are built with `-g` (their copies on the disk are stripped), and everything is built with frame pointers, so every stack can be walked. Every program loads at the same address, so only one program's symbols are loaded at a time.

## Writing programs

### In C

Add a `.c` file to `userspace/prog/` and run `make disk`; it's built and put on the disk automatically.

```c
#include "../libc/sys.h"
#include "../libc/print/print.h"

void _start(void) {
    printf("Hello from %s!\n", "KOS");
    char name[64];
    long n = readln(name, sizeof(name) - 1);
    name[n < 0 ? 0 : n] = '\0';
    printf("Hi, %s\n", name);
    exit(0);
}
```

Programs are freestanding and use KOS's own C library in `userspace/libc` (on the include path, so `#include "stdio.h"` works). clang builds it into the programs here, and `tcc` builds the same library for the programs it compiles on KOS. A program starts at `int main(int argc, char** argv)`, as anywhere else, or at its own `void _start(void)`, which must call `exit(status)` (0 for success; returning from `_start` is `exit(0)`); `crt1.c`'s `_start`, which calls `main`, is only used when a program has none of its own. Each header documents its part, and [`userspace/libc/README.md`](userspace/libc/README.md) is the index, with how KOS differs from standard C and POSIX:

| Header | What's in it |
|---|---|
| `sys.h` | The kernel's side: console I/O, memory, files (read, write, append, list folders, delete, make folders), file descriptors (`fd_open`, `fd_read`, `fd_write`, `fd_pipe`, `fd_dup2`...), arguments, starting other programs (with their stdin, stdout and stderr set: `spawn_io`) and waiting for their exit status, the clock, random numbers, windows with labels and buttons, and `last_error()` for why a call failed |
| `stdio.h` | `printf`, `dprintf` (to a file descriptor), `snprintf`, `asprintf`, `puts`, with widths, precision and `%f %e %g` |
| `string.h`, `ctype.h` | The usual string, memory and character functions |
| `stdlib.h` | `malloc`/`calloc`/`realloc`, `strtol`/`strtod`/`atoi`, `qsort`/`bsearch`, `rand` |
| `math.h` | `sin cos tan asin acos atan atan2 exp log log10 pow sqrt hypot floor ceil round fmod`..., written from scratch (`math.c` explains how) |
| `time.h` | `time`, `localtime`, `gmtime`, `mktime`, `strftime` |
| `net.h` | HTTP and HTTPS requests (any method, headers and body), `ping`, TCP connections (out, and listening for them coming in) and UDP sockets |
| `crypto.h` | SHA-256, SHA-512, HMAC-SHA256 and AES-256-GCM, done by the kernel; `crypto_equal` for comparing MACs; X25519, Ed25519 and base64 |
| `canvas.h` | Windows you draw pixels into, for graphics and games |
| `render3d.h` | A software 3D renderer for canvases: a camera, shapes, terrain, lighting and fog, with a depth buffer |
| `gl.h` | OpenGL 1.x for canvases, drawn by the Mac's GPU, with GLSL and HLSL shaders (needs KOS's own QEMU) |
| `unistd.h`, `fcntl.h`, `sys/stat.h`, `dirent.h`, `errno.h` | POSIX's file calls: `open`, `read`, `write`, `lseek`, `close`, `dup`, `dup2`, `pipe`, `fcntl`, `stat`, `fstat`, `access`, `mkdir`, `rmdir`, `unlink`, `rename`, `opendir`/`readdir`, `chdir`, `getcwd`, with Linux's `errno` values. `stdio.h` has `FILE` streams on top (`fopen`, `fread`, `fgets`, `fprintf`...). KOS keeps no file times yet, and has no execute bit: whatever can be read can be run |

See `userspace/prog/ui_demo.c` for a program with a window.

#### Exit statuses, file descriptors and pipes

Every program ends with an exit status (0-255): what it passed to `exit`, or 130 if Ctrl+C ended it, 137 if it was killed, and 128 plus the signal if it crashed without a handler for it: 139 for a bad address (SIGSEGV), 132 for an illegal instruction (SIGILL), 133 for `brk` (SIGTRAP), 135 for a misaligned one (SIGBUS). `proc_wait(id)` returns it, once the program is gone and whatever it wrote to files is on the disk.

A program has its own current folder, where its relative paths start: it begins in the folder of whoever started it (the shell's, or its parent's for `spawn`), and `fs_chdir` (`chdir`) changes it, for it and the programs it starts from then on. `cd` in ksh and in an ssh session does that, so a bare `ls` lists the right folder.

A program has file descriptors, as on Unix (`kernel/src/fd.rs`): 0, 1 and 2 are its stdin, stdout and stderr, and `printf`, `write_str` and `readln` use them. Whoever starts a program picks them: the console for `run` and the Programs window, nothing for `bg`, and the parent's own for `spawn`. `spawn_io(path, args, fds)` gives it others, so a shell can feed one program's output to another through a pipe (`fd_pipe`), or send it to a file (`fd_open`). A pipe holds 64 KiB; reading an empty one waits, and gets the end of the input once every program that could write to it has ended. KOS's filesystem reads and writes whole files, so an open file is a copy in kernel memory, written back when its last descriptor is closed or its program ends.

#### Syscalls

Under the library, a program talks to the kernel with `svc #n`, where `n` picks the syscall. Arguments go in `x0`-`x4`, and syscalls with several jobs (4-7, 12, 13, 15-19) take a sub-command in `x16`. The result comes back in `x0`: `-1` (`u64::MAX`) means it failed, and sub-command 5 of syscall 13 (`last_error()`) says why. Pointers are checked against the program's own memory, and a bad one fails instead of crashing anything. Strings passed with a length aren't NUL-terminated; the others are. The kernel side is `kernel/src/syscall.rs`.

| `svc` | `x16` | Arguments → result | libc |
|---|---|---|---|
| 0 | | status → never returns | `exit` |
| 1 | | byte → (to stdout) | `write_byte` |
| 2 | | data, len → (to stdout) | `write_bytes`, `write_str`, `printf` |
| 3 | | buf, max → length of a line from stdin; -1 at the end of the input (the console gives 0 if not in the foreground) | `readln` |
| 4 memory | 0 | size → pointer, or 0 | `alloc`, `malloc` |
| | 1 | size, n → pointer (size × n) | `alloc_n` |
| | 2 | size → zeroed pointer | `alloc_z`, `calloc` |
| | 3 | size, n → zeroed pointer | `alloc_n_z` |
| | 4 | → free heap bytes | `mem_free` |
| | 5 | → total heap bytes | `mem_total` |
| | 6 | pointer → 0 | `free` |
| | 7 | pointer → its size, or 0 | `mem_size`, `realloc` |
| | 8 | addr, len, prot, fixed → an mmap region's address (its pages are mapped when first touched; without fixed, a free addr is honored as a hint) | `mmap` |
| | 9 | addr, len → 0 | `munmap` |
| | 10 | addr, len, prot → 0 | `mprotect` |
| | 11 | addr, len → 0; frees the pages, which read as zeros again | `madvise` |
| | 12 | addr, len, fd, offset → 0; maps the open file's pages there (inside an mmap'd region), shared copy-on-write through the kernel's file cache | `ld.so` |
| 5 files | 0 | path, len, data, len → 0 | `fs_write` |
| | 1 | path, len, buf, max → file size | `fs_read`, `fs_size`, `fs_read_all` |
| | 2 | path, len, buf, max → listing size: lines of `d`/`f`, tab, size, tab, name | `fs_list` |
| | 3 | path, len → 0 | `fs_remove` |
| | 4 | path, len → 0 | `fs_mkdir` |
| | 5 | buf, max → length of the program's current folder | `fs_cwd`, `getcwd` |
| | 6 | path, len, read, write → 0; each 1 others may, 0 they may not, -1 unchanged (owner or root) | `fs_chmod` |
| | 7 | path, len, uid → 0 (root) | `fs_chown` |
| | 8 | path, len → owner uid \| others may read << 32 \| others may write << 33 | `fs_attrs` |
| | 9 | path, len → 0; makes it the program's current folder | `fs_chdir`, `chdir` |
| | 10 | path, len, `kos_stat_t*` → 0; its kind (file, folder), size, owner and flags | `fs_stat`, `stat` |
| | 11 | path, len, to, len → 0; moves or renames it, replacing a file (or empty folder) at `to` | `fs_rename`, `rename` |
| 6 windows | 0 | title, elements, count → window id | `ui_create_window` |
| | 1 | id → | `ui_close_window` |
| | 2 | → window id | `ui_test_window` |
| | 3 | id → 0 nothing, n + 1 button n clicked, -1 closed | `ui_poll_event` |
| | 4 | title, width, height → canvas id | `canvas_open` |
| | 5 | id, pixels, count → 0 | `canvas_present` |
| | 6 | id, event → 1 event, 0 none | `canvas_poll` |
| | 7 | id → | `canvas_close` |
| | 8 | text, len → 0; puts UTF-8 text (up to 1 MiB) on the desktop's clipboard | `clipboard_set` |
| | 9 | buf, max → the clipboard's length (copies what fits) | `clipboard_get`, `clipboard_text` |
| | 10 | title, len, body, len, flags (1: urgent) → its id; a notification from this program | `notify`, `notify_urgent` |
| 7 time | 0 | ms → (sleeps) | `sleep_ms` |
| | 1 | seconds → (sleeps) | `sleep_s` |
| | 2 | → ms since boot | `uptime_ms` |
| | 3 | → seconds since 1970 (UTC) | `unix_time`, `time` |
| | 4 | → time zone's offset from UTC, in seconds | `utc_offset`, `localtime` |
| | 5 | → nanoseconds since boot | `clock_gettime` |
| | 6 | → nanoseconds since 1970 (UTC) | `clock_gettime` |
| | 7 | ns → 0 slept, 1 a signal cut it short | `nanosleep`, `sleep`, `usleep` |
| 8 | | → (prints the registers) | `dump` |
| 9 | | → (gives up the time slice) | `yield` |
| 10 | 0 | buf, max → length of the arguments (what followed the name, as text) | `args`, `get_argv` |
| | 1 | buf, max → length of argv: NUL-ended strings, argv[0] first | (crt1's `main`) |
| | 2 | buf, max → length of the environment: NUL-ended `NAME=value` strings | `environ`, `getenv` |
| 11 | | buf, len → 0 (fills it with random bytes from the kernel's ChaCha20 generator) | `random_bytes`, `random_u64` |
| 12 network | 0 | request (`http_request_t*`) → status code; the kernel keeps the response | `http_request`, `http_get`, `http_post` |
| | 1 | buf, max → the kept response's body length | (inside `http_request`) |
| | 2 | buf, max → its headers' length (`Name: value` lines) | (inside `http_request`) |
| | 3 | host → round trip in ms | `ping` |
| | 4 | buf, max → length of this machine's address | `net_address` |
| | 5 | host, port → connection id | `tcp_connect` |
| | 6 | id, data, len → bytes sent | `tcp_send`, `tcp_send_str` |
| | 7 | id, buf, max, don't wait → bytes read; 0 closed; -2 nothing yet | `tcp_recv`, `tcp_try_recv`, `tcp_recv_line` |
| | 8 | id → | `tcp_close` |
| | 9 | port (0 = any) → socket id | `udp_open` |
| | 10 | id, to (`{host, port}`), data, len → 0 | `udp_send`, `udp_send_str` |
| | 11 | id, buf, max, from (`{IPv4 address, port}`, may be null), don't wait → datagram length; -2 nothing yet | `udp_recv`, `udp_try_recv` |
| | 12 | id → | `udp_close` |
| | 13 | port → listener id | `tcp_listen` |
| | 14 | id, from (`{IPv4 address, port}`, may be null), don't wait → connection id; -2 nothing yet | `tcp_accept`, `tcp_try_accept` |
| | 15 | id → | `tcp_listen_close` |
| | 16 | host → its IPv4 address (a << 24 \| b << 16 \| c << 8 \| d) | `getaddrinfo`, `gethostbyname` |
| 13 processes | 0 | path, args → task id (it gets the caller's stdin, stdout and stderr) | `spawn` |
| | 1 | id → its exit status, once it has ended | `proc_wait`, `run_program` |
| | 2 | id → 0 | `proc_kill` |
| | 3 | → this program's id | `proc_self` |
| | 4 | id → 1 running, 0 not | `proc_running` |
| | 5 | buf, max → length of why the last call failed | `last_error` |
| | 6 | path, args, `int fds[3]` → task id; its stdin, stdout and stderr are the caller's `fds[0..3]` (-1: the same one) | `spawn_io` |
| | 7 | buf, max → length of a line per task (id, core, state, CPU %, kind, name; tab-separated), then `core` lines with each core's idle % | `proc_tasks` |
| | 8 | → the uid this program acts as | `getuid` |
| | 9 | uid, buf, max → length of that account's name (or the number) | `user_name` |
| | 10 | name → that account's uid | `user_id` |
| | 11 | name, password, len → that account's uid if the password is right (slow on purpose) | `user_login` |
| | 12 | uid → 0; act as uid from now on (only programs root started) | `set_uid` |
| | 13 | path, `struct kos_spawn*` (argv, environment or null for the caller's, `fds[3]`) → task id | `posix_spawn` |
| | 14 | → the id of the program that started this one, or 0 | `getppid` |
| | 15 | id, signal → 0 (signal 0 only checks it's there) | `kill`, `raise` |
| | 16 | dispatcher, handled mask, ignored mask, `SA_ONSTACK` mask, `0x55437478` → 0; with that last, the dispatcher gets x0 = the signal, x1 = a `siginfo_t`, x2 = a `ucontext_t`, and faults are signals too (without it, x1 = the registers alone: programs built before it) | `sigaction`, `signal` |
| | 17 | how (0 block, 1 unblock, 2 set, 3 ask), set → the blocked mask before | `sigprocmask` |
| | 18 | `ucontext_t*` → back where the handler interrupted the program, or where it changed the registers to | (the libc's dispatcher) |
| | 19 | → pending signals | `sigpending` |
| | 20 | mask → waits for a signal with only mask blocked | `sigsuspend`, `pause` |
| | 21 | entry, stack, arg, thread pointer, clear_tid → a new thread's id; it runs entry(arg) | `pthread_create` |
| | 22 | → ends the calling thread (the program, if it's the last); 0 goes into its clear_tid, waking joiners | `pthread_exit` |
| | 23 | `u32*`, expected, timeout ns (or -1) → 0 woken, -2 timed out, -3 a signal came; fails if it isn't expected | mutexes, `pthread_cond_wait`, `sem_wait` |
| | 24 | `u32*`, n → how many waiters it woke | `pthread_mutex_unlock`, `pthread_cond_signal` |
| | 25 | → the calling thread's id | `gettid` |
| | 26 | `u64[4]` → 0; the TLS image: address, `.tdata` size, size, alignment | `pthread_create` |
| | 27 | thread id, signal → 0 | `pthread_kill` |
| | 28 | signal set → the signal taken | `sigwait`: waits for one of them, without running a handler |
| | 29 | → how many cores run programs | `sysconf(_SC_NPROCESSORS_ONLN)` |
| | 30 | → the child's id, and 0 in the child (copy-on-write) | `fork`, `vfork` |
| | 31 | path, `struct kos_spawn*` (its `fds` ignored) → only returns if it failed; the caller becomes that program, keeping its id and descriptors | `execve` and the exec family |
| | 34 | id (0: the caller), pgid (0: its own id) → 0; the caller or a child of it, into a group in the caller's session | `setpgid`, `setpgrp` |
| | 35 | id (0: the caller) → its process group | `getpgid`, `getpgrp` |
| | 36 | → the new session's id; the caller leads a new session and group (not if it leads a group already) | `setsid` |
| | 37 | id (0: the caller) → its session | `getsid` |
| | 38 | pgid (0: the caller's), signal → 0; to every program in the group | `kill(-pgid)`, `killpg` |
| | 39 | `u64[5]` → 0; for the dynamic linker: the program's base, program headers, their count, entry point, and the linker's own base (all 0 for a static program) | `ld.so` |
| | 40 | `u64[5]` → 0; replaces the TLS image new threads copy: address, `.tdata` size, size, alignment, offset from the thread pointer | `ld.so` |
| | 41 | `u64[5]` → 0; the TLS image, as 40 takes it | `pthread_create` |
| | 42 | buf, max → the length of the absolute path of the file the caller was loaded from | `ld.so` (`$ORIGIN`, `dladdr`) |
| | 43 | `const stack_t*` new or 0, `stack_t*` old or 0 → 0; the calling thread's alternate signal stack | `sigaltstack` |
| | 44 | which (0 or 1) → Linux's `AT_HWCAP` or `AT_HWCAP2` bits for this CPU, from its ID registers (never SVE or pointer authentication) | `getauxval` |
| 14 | | buf → 0 (fills a `utsname_t`) | `uname` |
| 15 crypto | 0 | data, len, out → 0 (32-byte SHA-256) | `sha256` |
| | 1 | data, len, out → 0 (64-byte SHA-512) | `sha512` |
| | 2 | key, len, data, len, out → 0 (32-byte HMAC-SHA256) | `hmac_sha256` |
| | 3 | `aead_t*` → 0 (encrypts in place, writes the tag) | `aes_gcm_seal` |
| | 4 | `aead_t*` → 0, or -1 if the tag doesn't match (decrypts in place) | `aes_gcm_open` |
| | 5 | password, len, out, max → the Argon2id PHC string's length (NUL-terminated in out) | `argon2id_hash` |
| | 6 | password, len, PHC string → 1 if it matches, else 0 | `argon2id_verify` |
| 17 file descriptors | 0 | path, len, flags (`FD_READ`, `FD_WRITE`, `FD_CREATE`, `FD_TRUNCATE`, `FD_APPEND`...: Linux's `O_*` values) → fd | `fd_open` |
| | 1 | fd, buf, max, don't wait → bytes read; 0 at the end; -2 nothing yet | `fd_read`, `fd_read_now`, `fd_read_all` |
| | 2 | fd, data, len, don't wait → bytes written; -2 no room yet | `fd_write`, `fd_write_now`, `dprintf` |
| | 3 | fd → 0 (or -1 if writing the file back failed) | `fd_close` |
| | 4 | fd, offset, whence → the new position | `fd_seek` |
| | 5 | fd, to → to | `fd_dup2` |
| | 6 | fd → a new fd for the same thing | `fd_dup` |
| | 7 | `int fds[2]` → 0 (`fds[0]` reads what `fds[1]` writes) | `fd_pipe` |
| | 8 | fd → 1 if it's a terminal (the console or a pty), else 0 | `fd_isatty`, `isatty` |
| | 9 | fd, `kos_stat_t*` → 0; its kind (file, console, nothing, pipe, socket), size and who opened it | `fd_stat`, `fstat` |
| | 10 | 1 (TCP) or 2 (UDP) → a socket fd | `socket` |
| | 11 | fd, port → 0 | `bind` |
| | 12 | fd → 0 | `listen` |
| | 13 | fd, IPv4 address, port → 0, once connected | `connect` |
| | 14 | fd, from (`{address, port}`, may be null), don't wait → a new fd; -2 none yet | `accept` |
| | 15 | fd, data, len, address, port → bytes sent | `send`, `sendto` |
| | 16 | fd, buf, max, from, don't wait → bytes read; -2 nothing yet | `recv`, `recvfrom` |
| | 17 | fd, out (`{address, port}`), peer → 0 | `getsockname`, `getpeername` |
| | 18 | `struct pollfd*`, n, timeout ms (-1 for ever) → how many are ready; -2 a signal came | `poll`, `select` |
| | 19 | fd, how → 0 | `shutdown` |
| | 20 | fd, length → 0 | `ftruncate` |
| | 21 | fd (a terminal), `struct termios*` → 0 | `tcgetattr` |
| | 22 | fd (a terminal), `const struct termios*`, flush → 0; flush 1 drops typed input first | `tcsetattr` |
| | 23 | fd (a terminal) → 0; drops typed input not yet read | `tcflush` |
| | 24 | fd, on → 0; whether exec closes it | `fcntl(F_SETFD)`, `O_CLOEXEC` |
| | 25 | fd → 1 if exec closes it, else 0 | `fcntl(F_GETFD)` |
| | 26 | `int[2]` → 0; two connected Unix-domain stream sockets | `socketpair` |
| | 27 | fd, data, len, `const int* fds`, nfds \| dont_wait << 32 → bytes sent; the descriptors go with them | `sendmsg` (SCM_RIGHTS) |
| | 28 | fd, buf, max, `int fds[max_fds + 1]`, max_fds \| dont_wait << 32 → bytes read; descriptors sent with them, then -1 (-2: some didn't fit) | `recvmsg` (SCM_RIGHTS) |
| | 29 | `int fds[2]` → 0; a new pseudo-terminal: `fds[0]` its master, `fds[1]` its slave | `openpty`, `forkpty` |
| | 31 | fd, buf, max → the length of the open file's absolute path | `fchmod` |
| | 30 | fd, op, arg → see `TTY_*` in syscall.rs: 0/1 get/set the size (`u16[4]`; setting sends SIGWINCH), 2/3 get/set the foreground process group, 4 make it the caller's controlling terminal, 5 a pty's number | `ioctl(TIOCGWINSZ/TIOCSWINSZ/TIOCSCTTY)`, `tcgetpgrp`, `tcsetpgrp`, `ttyname` |
| 16 sound | 0 | hz → 0 (a steady tone until the next sound; 0 is silence) | `snd` |
| | 1 | → 0, once the beep is over | `beep` |
| | 2 | notes, len → 0 once the tune is over, or -1 for bad notes | `play` |
| | 3 | → 0 (stops whatever is playing) | `snd_stop` |
| | 4 | → 1 if something is playing, else 0 | `snd_busy` |
| | 5 | path, len → 0 once the WAV file is over, or -1 (`last_error` says why) | `play_file` |
| 18 GPU | 0 | → 1 if QEMU has the kos-gl device, else 0 | `kgl_available` |
| | 1 | width, height → context (one per canvas) | `kgl_open` |
| | 2 | context, commands, len, frame (or 0) → 0; with a frame, the finished picture is copied into it | `kgl_swap`, `glFlush` |
| | 3 | context \| program << 32, request, len, log, max → 0, or 1 with the compiler's messages in log | `kgl_hlsl_program` |
| | 4 | context → 0 | `kgl_close` |
| 19 system | 0 | → never returns (PSCI SYSTEM_OFF: QEMU exits, the Pi 5 halts) | (the `poweroff` command) |
| | 1 | → never returns (PSCI SYSTEM_RESET) | |

Calls that copy something out (a file, a listing, a response) return its full length, even when the buffer was smaller, so passing a buffer of 0 bytes asks how big it is. The libc functions do that for you: ask the size, allocate, then copy.

For graphics and games, `userspace/libc/canvas.h` gives a program a window it draws pixels into: lines, rectangles, circles and text, with mouse and keyboard events, presented a whole frame at a time. `canvas_demo` is a sketch pad with a bouncing ball, and `calculator` a scientific calculator (click or type an expression with `sin`, `cos`, `exp`, `ln`, `log`, `^`, `pi` and `e`; Enter for the result); their sources in `userspace/prog/` show how it fits together.

For 3D, `userspace/libc/render3d.h` draws onto a canvas. Set a camera (`r3d_look_at`), then between `r3d_begin` and `r3d_end` place boxes, cones, cylinders, spheres, your own meshes, lines and heightfield terrain, moved by a model transform with push and pop for models made of parts. It does the perspective, clipping, flat shading by a sun, fog and the depth buffer, at a fraction of the window's size for chunky pixels (optionally with CRT scanlines), and `r3d_project` puts labels on things. `demo3d` is a scene to fly round with one of everything in it, and Powder Run (`games/powder/`) is a game built on it.

For 3D drawn by the Mac's GPU instead, with your own shaders in GLSL or HLSL, see [3D on the GPU](#3d-on-the-gpu).

Assembly (`.s`) files in `userspace/prog/` work the same way.

### Outside this repo

`tools/kos-cc` builds programs from anywhere on your computer: `cargo run --release -p kos-cc -- game.c` writes `game.elf`, linked with `userspace/libc` (which is on the include path, so `#include "stdio.h"`, `"net.h"` and so on). `-o` names the output, `--b64` also writes `<out>.b64`, and anything after `--` goes to clang. Put the `.elf` in `disk/`, `make disk`, and `run game.elf` (or the `.elf.b64` in `disk/programs/`, for the Programs window).

### Libraries and dynamic linking

Programs are dynamically linked: the C library is one file, `/.kos/lib/libc.dylib`, that every C, Swift and V program on the disk shares, so a fix to it reaches them all without rebuilding them (and `/bin` is a quarter the size). A `.dylib` on KOS is an ELF shared object, as on Linux; only the name is macOS's.

A dynamically linked program names its interpreter, `/.kos/lib/ld.so` (`userspace/ld/`): the kernel loads the program as it always does, loads the linker below it (at `0x4000_0000`) and starts the linker instead, telling it where the program is (`DL_INFO`, like Linux's auxiliary vector). The linker loads the libraries the program needs (`DT_NEEDED`) and theirs, looking in `LD_LIBRARY_PATH`, the needing file's `DT_RUNPATH` (`$ORIGIN` is its folder), then `/.kos/lib` and `/lib`; relocates everything, binding every symbol at once; gives libraries' thread-local variables room in every thread's TLS block; runs their constructors; and jumps to the program's entry point.

Programs share their libraries' memory. The linker maps each segment of a library from the kernel's file cache (memory syscall 12) instead of copying it in: every program using `libc.dylib` maps the same physical pages, read-only, and only a page one of them writes to (relocated data, mostly) becomes its own copy, as after `fork`. The cache keeps pages by file and checks each against the file as it's mapped, so an upgraded library gets fresh pages while programs already running keep the old ones; it holds at most 32 MiB, dropping the files used longest ago. A small program like `cat` takes 33 pages (132 KB) of memory instead of 116.

`dlfcn.h` loads more at run time: `dlopen` (by name, or by a path with a `/`), `dlsym` (with `RTLD_DEFAULT` and `RTLD_NEXT`), `dlclose`, `dlerror` and `dladdr`, plus `dl_iterate_phdr` in `link.h`. `RTLD_LOCAL` (the default) keeps a library's symbols out of the global scope; `RTLD_GLOBAL` puts them in. A library loaded by `dlopen` can have thread-local variables too: every thread's TLS block has 8 KiB of room for them, as with glibc. Threads made after the `dlopen` and the thread calling it get their initial values; other threads that already existed see them start at zero. `/programs/dl_demo` tries all of it, with two libraries in `/programs/lib` (`make test` runs it).

To build a library, link `-fPIC` objects with `-Wl,-shared -Wl,-soname,lib<name>.dylib` (clang's bare-metal driver ignores a plain `-shared`), and to build a program that uses one, link with `crt1.o`, `build/libc.dylib` and `-Wl,--dynamic-linker=/.kos/lib/ld.so`: the Makefile's `DYLIB_CC`, `DYN_CC` and `USER_LIBC` do this, and `userspace/prog/lib/` and `dl_demo`'s rule are the examples. On KOS itself, `tcc` does the same: `tcc -o prog prog.c` makes a program dynamically linked with `/.kos/lib/libc.dylib` (a few KB), `tcc -shared -o libfoo.dylib foo.c` a library, `-lfoo` links one from `/.kos/lib` (or `-L`), `-rdynamic` lets libraries the program loads call its own functions, and `-static` links `libc.a` in as before. A program needn't be named `.elf`: one without an extension runs if it's an ELF. Running a program with `LD_DEBUG` set (`LD_DEBUG=1 prog`) makes `ld.so` print where it loads each library, for finding which one a crash address is in. Statically linked programs still work and can't `dlopen`: Rust commands (Rust's prebuilt core isn't position-independent), Erlang, `tcc -static`'s, and anything linked with `build/libc.a`.

### 3D on the GPU

KOS programs can draw 3D with the Mac's graphics card. `userspace/libc/gl.h` is OpenGL for canvases: the classic OpenGL 1.x API (`glBegin`/`glEnd`, vertex arrays, the matrix stack, textures, lights, fog, blending), plus vertex and fragment (pixel) shaders written in GLSL, OpenGL's own shading language, or in HLSL, Direct3D's. The program draws into an ordinary canvas window, which moves, overlaps and closes like any other; only the drawing inside it happens on the GPU.

Try `glsl_demo` or `hlsl_demo` (their sources are in `userspace/prog/`): the same cube shaded by GLSL or by HLSL, with a texture, lighting and colours that shift over time, spinning above a floor lit and fogged by plain OpenGL. Space pauses it, and `q` quits and prints how many frames it drew.

#### What you need

The drawing is done by a device that only KOS's own QEMU has, so run KOS on that one: build it with `make qemu` (which needs `brew install ninja cmake`, and takes a few minutes the first time), and `make run-gui` uses it from then on, adding the device (`-device kos-gl-device`) by itself. KOS.app, from `make package`, comes with it. On any other QEMU, Homebrew's included, everything else in KOS works as before, but `kgl_open` fails and `kgl_error()` says why; `kgl_available()` asks first.

#### A first program

`kgl_open` gives a canvas a GL context the canvas's size. Draw as in any OpenGL program, then `kgl_swap()` sends the frame to the GPU, waits for it and shows it in the window (it calls `canvas_present` for you):

```c
#include "sys.h"
#include "stdio.h"
#include "canvas.h"
#include "gl.h"

void _start(void) {
    canvas_t c;
    canvas_open(&c, "Triangle", 640, 480);
    if (kgl_open(&c) < 0) { printf("%s\n", kgl_error()); exit(1); }
    for (float angle = 0;; angle += 1) {
        canvas_event_t e;
        while (canvas_poll(&c, &e) > 0)
            if (e.kind == CANVAS_CLOSED) { kgl_close(); canvas_close(&c); exit(0); }
        glClearColor(0.1f, 0.1f, 0.2f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glLoadIdentity();
        glRotatef(angle, 0, 0, 1);
        glBegin(GL_TRIANGLES);
        glColor3f(1, 0, 0); glVertex2f(-0.5f, -0.5f);
        glColor3f(0, 1, 0); glVertex2f(0.5f, -0.5f);
        glColor3f(0, 0, 1); glVertex2f(0, 0.5f);
        glEnd();
        kgl_swap();
        sleep_ms(10);
    }
}
```

Drop it in `userspace/prog/` and `make disk`, build it from anywhere with `kos-cc` (above), or compile it with `tcc` inside KOS, which uses the same library. A program has one context at a time; `kgl_close()` ends it, and the kernel closes it anyway when the program ends.

#### The OpenGL you get

It's OpenGL 1.x as the old tutorials teach it:

| Area | Calls |
|---|---|
| Frames | `glClear`, `glClearColor`, `glClearDepth`, `glViewport`, `glScissor`, `glFlush`/`glFinish`, `glGetError`, `glGetString` |
| State | `glEnable`/`glDisable`/`glIsEnabled` (depth test, blending, face culling, scissor, polygon offset, lighting, lights 0-3, colour material, 2D textures, fog, alpha test), `glBlendFunc`, `glDepthFunc`, `glDepthMask`, `glColorMask`, `glCullFace`, `glFrontFace`, `glPolygonOffset`, `glAlphaFunc` |
| Matrices | `glMatrixMode`, `glLoadIdentity`, `glLoadMatrixf`, `glMultMatrixf`, `glPushMatrix`/`glPopMatrix` (32 deep for the modelview, 4 for the projection), `glTranslatef`, `glRotatef`, `glScalef`, `glOrtho`, `glFrustum`, `gluPerspective`, `gluLookAt`, `gluOrtho2D` |
| Vertices | `glBegin`/`glEnd` with `glVertex`, `glColor`, `glNormal` and `glTexCoord`, every primitive including quads, quad strips and polygons; vertex arrays (`glVertexPointer`, `glColorPointer`, `glNormalPointer`, `glTexCoordPointer`) drawn with `glDrawArrays` or `glDrawElements` |
| Textures | `glGenTextures`, `glBindTexture`, `glActiveTexture` (units 0-7), `glTexImage2D` (RGBA or RGB bytes, or `uint32_t` 0xAARRGGBB pixels, up to 4096 × 4096), `glTexParameteri` (filters and wrapping), `glGenerateMipmap`, `glDeleteTextures` |
| Lights and fog | `glLightfv`, `glLightModelfv`, `glMaterialfv`, `glMaterialf`, `glFogi`/`glFogf`/`glFogfv` (linear, exp and exp2) |
| Buffers (modern style) | `glGenBuffers`, `glBindBuffer` (`GL_ARRAY_BUFFER`, `GL_ELEMENT_ARRAY_BUFFER`), `glBufferData`, `glBufferSubData`, `glDeleteBuffers`, `glGenVertexArrays`, `glBindVertexArray`, `glDeleteVertexArrays`, `glVertexAttribPointer` (locations 0-7), `glEnableVertexAttribArray`/`glDisableVertexAttribArray`, `glPolygonMode` |
| Shaders | `glCreateShader`, `glShaderSource`, `glCompileShader`, `glGetShaderiv`, `glGetShaderInfoLog`, `glDeleteShader`, `glCreateProgram`, `glAttachShader`, `glDetachShader`, `glLinkProgram`, `glGetProgramiv`, `glGetProgramInfoLog`, `kgl_glsl_program`, `kgl_hlsl_program`, `glUseProgram`, `glDeleteProgram`, `glGetUniformLocation`, `glUniform1f`-`4f`, `1i`-`4i`, the `fv`/`iv` arrays, `glUniformMatrix3fv`, `glUniformMatrix4fv` |

Lighting is OpenGL's per-vertex (Gouraud) model, with ambient, diffuse and specular light, positional or directional, and no attenuation or spotlights. Textures are always combined with the colour by multiplying (`GL_MODULATE`), start out `GL_LINEAR` without mipmaps and repeating, and a unit with no texture bound reads as white. Missing are display lists, `glTexSubImage2D`, line widths, point sizes, the stencil buffer and the texture matrix. Shading is always smooth: `glShadeModel` is accepted and does nothing.

#### GLSL shaders

GLSL is OpenGL's own shading language, and the shaders are made the usual OpenGL way:

```glsl
// vertex shader
#version 410
uniform mat4 kos_mvp;        // filled in from the matrix stack at every draw
in vec4 kos_position;
in vec2 kos_texcoord;
out vec2 uv;
void main() { gl_Position = kos_mvp * kos_position; uv = kos_texcoord; }
```

```glsl
// fragment shader
#version 410
uniform float time;          // set with glUniform1f
uniform sampler2D tex;       // texture unit 0
in vec2 uv;
out vec4 color;
void main() { color = texture(tex, uv + vec2(time, 0)); }
```

```c
GLuint vs = glCreateShader(GL_VERTEX_SHADER);
glShaderSource(vs, 1, &vs_source, NULL);
glCompileShader(vs);                    // check GL_COMPILE_STATUS and glGetShaderInfoLog
... the same for the fragment shader ...
GLuint p = glCreateProgram();
glAttachShader(p, vs);
glAttachShader(p, fs);
glLinkProgram(p);                       // check GL_LINK_STATUS and glGetProgramInfoLog
glUseProgram(p);
```

`kgl_glsl_program(vs_source, fs_source)` does all of that in one call, returning 0 with the messages in `kgl_error()` if something didn't compile. `glsl_demo` uses the long way.

The shaders are GLSL 4.10, the newest the Mac's OpenGL has (versions 150 to 410 work, and a source with no `#version` gets 410). How they meet the rest of OpenGL:

- **Vertex inputs**, the modern way: put vertices in a buffer, describe them with a vertex array object, and declare each input with its location, just as on the Mac:

  ```c
  glGenVertexArrays(1, &vao); glBindVertexArray(vao);
  glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);  // layout(location = 0) in vec3 pos;
  glEnableVertexAttribArray(0);
  ...
  glDrawArrays(GL_TRIANGLES, 0, 3);       // or glDrawElements with a GL_ELEMENT_ARRAY_BUFFER
  ```

  Locations 0 to 7 work, with floats or normalized/unnormalized integer types (all reaching the shader as floats), interleaved or not; `glPolygonMode(GL_FRONT_AND_BACK, GL_LINE)` gives wireframe. There's no `glGetAttribLocation`, so give every input a `layout(location = N)`. Buffers are kept in the program's memory and each draw sends the vertices it uses, so a buffer costs nothing on the GPU, but a draw of a big buffer costs the same every frame.
- **Vertex inputs**, the old way: with no `glVertexAttribPointer` array enabled, inputs come from `glBegin`/`glEnd` and the old arrays. Declare `in vec4 kos_position` (`w` is 1 unless you give one), `in vec4 kos_color`, `in vec3 kos_normal` and `in vec2 kos_texcoord`, or use your own names with `layout(location = 0)` to `3` in that order.
- **Between the shaders**, outputs meet inputs by name. Write `gl_Position`, and one `out vec4` colour from the fragment shader.
- **Uniforms and matrices** work as in any OpenGL: column-major, so `kos_mvp * kos_position`. `kos_mvp`, `kos_modelview` and `kos_projection` are filled in from the matrix stack, as for HLSL below.
- **Textures:** a `sampler2D` reads texture unit 0 unless you point it elsewhere with `glUniform1i(glGetUniformLocation(p, "tex"), unit)`.
- **Differences from a desktop OpenGL:** a shader is compiled on its own by `glCompileShader`, and `glAttachShader` takes a copy of its source then, so a shader can be deleted straight after. Each program is separable underneath (see How it works); the device declares the `gl_PerVertex` block that needs for you. There are no geometry, tessellation or compute shaders, no instancing, and no integer vertex inputs (`ivec`).

#### HLSL shaders

`kgl_hlsl_program(vs_source, vs_entry, ps_source, ps_entry)` compiles a vertex shader and a pixel shader into a program. Each is a function in some HLSL source, and both can be in the same source:

```hlsl
float4x4 kos_mvp;            // filled in from the matrix stack at every draw
float time;                  // set with glUniform1f
Texture2D tex : register(t0);
SamplerState smp : register(s0);

struct VSIn  { float4 pos : POSITION; float2 uv : TEXCOORD0; };
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

VSOut vs_main(VSIn v) {
    VSOut o;
    o.pos = mul(kos_mvp, v.pos);
    o.uv = v.uv;
    return o;
}

float4 ps_main(VSOut i) : SV_Target {
    return tex.Sample(smp, i.uv + float2(time, 0));
}
```

```c
GLuint p = kgl_hlsl_program(src, "vs_main", src, "ps_main");
if (!p) printf("%s\n", kgl_error());    // the compiler's messages, with line numbers
GLint time_at = glGetUniformLocation(p, "time");
...
glUseProgram(p);                        // glUseProgram(0) goes back to plain OpenGL
glUniform1f(time_at, t);
glBindTexture(GL_TEXTURE_2D, tex);
draw_things();                          // glBegin/glEnd or arrays, as usual
```

While a program is in use, every draw goes through its shaders instead of the lights, fog, alpha test and textures above; the depth test, blending, culling and the rest still apply. How the shaders meet the rest of OpenGL:

- **Vertex inputs** come from what you give each vertex, by semantic: `POSITION` (a `float4`, with `w` 1 unless you give one), `COLOR` (`float4`), `NORMAL` (`float3`) and `TEXCOORD0` (`float2`). Using any other input semantic is a compile error that says so.
- **Between the shaders**, the vertex shader's outputs reach the pixel shader's inputs by matching semantics, as in Direct3D, whatever order or structs they're declared in. The vertex shader must output `SV_Position`, and the pixel shader `SV_Target`.
- **Uniforms** are the shader's globals and the members of its `cbuffer`s. `glGetUniformLocation(p, "name")` finds one by its own name, including inside a cbuffer (`cbuffer Light { float3 sun; }` is just `"sun"`), and arrays take the `fv` calls with a count. A uniform a shader doesn't declare, or the compiler optimised away, is quietly ignored, as in OpenGL.
- **Matrices** given to `glUniformMatrix4fv` are in OpenGL's column-major order, the same as `glLoadMatrixf`; in HLSL multiply them as `mul(m, v)`. Declare `float4x4 kos_mvp` (projection × modelview), `kos_modelview` or `kos_projection`, and they're set from the matrix stack at every draw, so `glRotatef` and friends move HLSL-shaded things too.
- **Textures:** `Texture2D t : register(t2)` samples whatever is bound to texture unit 2 (`glActiveTexture(GL_TEXTURE2)` then `glBindTexture`), with that texture's own filtering and wrapping. Texture coordinate (0, 0) is the first pixel given to `glTexImage2D`, its top-left corner.
- **Coordinates:** clip space is OpenGL's, with z from -w to w, which is what `gluPerspective` and `glOrtho` produce. Direct3D-style projections, with z from 0 to w, still work. In the pixel shader, `SV_Position`'s y counts up from the bottom of the window, as in OpenGL (Direct3D counts down from the top).

Compiling happens on the Mac, so the first program takes a moment; compile your programs once at startup, not every frame. Only vertex and pixel shaders are supported: no geometry, tessellation or compute shaders.

#### When something goes wrong

`kgl_error()` says why the last `kgl_` call failed: no GPU, a second context, the compiler's messages for a shader, or what the GPU rejected. `kgl_swap()` returns -1 when the GPU rejected something in the frame (a program number that doesn't exist, say), and the message names it. Mistakes OpenGL itself would flag, like `glEnd` without `glBegin` or a stack overflow, set `glGetError()`, as usual.

#### How it works

There are four pieces, from the program down to the Mac:

1. **The library** (`userspace/libc/gl.c`) keeps all of OpenGL's state in the program: the matrix stacks, the current colour, normal and texture coordinate, the lights, fog and enables. Drawing calls add commands to a buffer instead of doing anything right away. Each draw carries its own vertices, 13 floats apiece (position, colour, normal, texture coordinate), with quads, quad strips and polygons turned into triangles first, since the GPU side has no quads. The state the fixed-function pipeline needs is one command, sent before a draw whenever it has changed. The buffer goes to the kernel when the frame is done (`kgl_swap`), when it reaches 4 MiB, before compiling a shader, and on `glFlush`. Big draws and textures are split so no single command is too big for the kernel.
2. **The kernel** (`kernel/src/drivers/virtio/kgl.rs`, behind syscall 18) carries the commands without looking inside them. It knows which program opened which context, so a program can only use its own, and closes a program's contexts when it ends. It sends one request at a time to the device and puts the caller to sleep until the device's interrupt says it's done. When the request asks for the frame, the finished picture is copied into the canvas's pixels.
3. **The device** (`tools/qemu/hw/display/kos-gl.c`) is a virtio device that exists only in KOS's QEMU (virtio id 63, unregistered). It's where the drawing happens, with macOS's OpenGL 4.1 (OpenGL.framework). Each KOS context gets its own OpenGL context, rendering offscreen into a framebuffer the size of the canvas, with a depth buffer. Commands become OpenGL calls; plain-OpenGL draws go through a built-in shader that does the old fixed-function lighting, texturing, fog and alpha test; and every command is checked first, so a bad one stops its request with an error instead of upsetting anything else. After a frame, the device reads the picture back (flipping it, since OpenGL's rows go bottom to top) for the kernel to hand to the program. GLSL shaders go straight to OpenGL: the device adds a `#version` if there's none and declares `gl_PerVertex` for vertex shaders (separable programs must, on the Mac), with a `#line` so error line numbers stay the program's own, and binds the `kos_` input names to the slots it feeds.
4. **The HLSL compiler** (`tools/kos-hlslc`) is a small program that QEMU runs next to itself whenever a shader is compiled. glslang (`tools/glslang`) turns the HLSL into SPIR-V, and SPIRV-Cross (`tools/spirv-cross`) turns that into GLSL, which OpenGL compiles. On the way, it gives the vertex inputs the slots the device feeds (`POSITION` 0, `COLOR` 1, `NORMAL` 2, `TEXCOORD0` 3), lines the two shaders' semantics up, and names each texture sampler after its register (`kos_t2_s0`) so the device knows which unit it reads. Each shader becomes a separate OpenGL program, joined in a program pipeline, so the two shaders never have to agree about their uniforms. The device finds uniforms by name, and transposes an HLSL program's matrices on the way in, since HLSL's `mul(m, v)` becomes `v * m` in GLSL (a GLSL program's are left as they are).

A 640 × 480 frame is about 1.2 MB of pixels copied back, plus its vertices going the other way. On an Apple silicon Mac, `hlsl_demo` runs at about 90 frames a second, held back mostly by its own 10 ms sleep.

#### Building it, and what's vendored

`make qemu` builds two things into `build/qemu/`. The first is QEMU itself, from `tools/qemu` (QEMU 11.1.1, the release source without its firmware sources in `roms/`), configured for 64-bit Arm only, with the macOS window, and with `--disable-pvg`: QEMU's Apple paravirtualized graphics device doesn't build with the macOS 27 SDK, and KOS doesn't use it. The second is `kos-hlslc`, built with CMake from `tools/kos-hlslc`, `tools/glslang` (16.6.0) and `tools/spirv-cross` (vulkan-sdk-1.4.363.0), and copied next to QEMU, where the device looks for it. To use another one, give the device its path: `-device kos-gl-device,hlslc=/path/to/kos-hlslc`. The vendored trees are marked `linguist-vendored` in `.gitattributes`, except `kos-gl.c`, which is KOS's own.

`make package` builds the same QEMU, then puts it in KOS.app along with `kos-hlslc`, which only needs libraries every Mac has. The app's launcher adds the device when `kos-hlslc` is there. Passing `QEMU_BIN=...` packages a different QEMU instead, without GPU drawing.

glslang's HLSL support is deprecated upstream, to be removed in a future major release. The vendored 16.6.0 has it, so nothing changes until someone updates glslang; at that point, keep a 16.x or switch to Microsoft's DXC.

### Games

Each folder in `games/` is a game, built from all of its `.c` and `.s` files (linked with the libc) into one program named after the folder: `make games` builds them, and `make disk` puts each on the disk as `/games/<name>.elf`, so `games/powder/` is `run /games/powder.elf`. There are five so far: Glowfly (`games/glowfly/`), a one-button firefly game; Powder Run (`games/powder/`), a 3D downhill ski game drawn with `render3d.h`; Updraft (`games/updraft/`), a 3D paper glider in a desert canyon, also on `render3d.h`; Sandbox (`games/sandbox/`), a falling-sand toy of sand, water, oil, fire, lava and more; and Voxel (`games/voxel/`), a 3D voxel world in Rust. Each C game's folder has a README that says how to play.

A game folder with a `Cargo.toml` is a Rust game instead: a workspace member named after the folder, `#![no_std]`, built by cargo for `aarch64-unknown-none` and linked with `build/libc.a`. Unlike a Rust command (below), it can have dependencies (`voxel` uses `glam`).

### System commands

A `.c` file in `userspace/cmd/` is a system command instead: `make disk` puts it in `/bin` (not the Programs window), and typing its name in the shell runs it, with whatever follows as its arguments. `args()` / `get_argv()` in `sys.h` read them. `userspace/cmd/grep.c` is the first one: `grep [-i] [-n] <text> [file]...`, which reads stdin with no file, so it works in a pipe (as do `wc` and `sha256`), and exits with 0 if a line matched and 1 if none did. `run` and `bg` pass arguments too: `run /programs/prog.elf.b64 a b`. Programs in `/programs` run by name too, but a command in `/bin` wins if both have the name. A command may also be a plain `.elf` (as `make otp`'s `erl`, `elixir` and `iex` are); `<name>.elf.b64` wins over `<name>.elf` in the same folder.

A command is one file, `userspace/cmd/<name>.<ext>`, or a folder, `userspace/cmd/<name>/`, whose files are built together. The extension says the language, one per command: C or assembly (`.c`, `.s`, `.S`), Embedded Swift (`.swift`, with the frameworks: see [In Swift](#in-swift)), Rust (`.rs`), V (`.v`: [In V](#in-v)), Elixir (`.ex`) or Gleam (`.gleam`). A Rust command is `#![no_std]` and `#![no_main]`, with a panic handler and either `#[unsafe(no_mangle)] extern "C" fn main(argc: i32, argv: *const *const c_char) -> i32`, which the libc's `_start` calls, or a `_start` of its own; a folder's crate root is `main.rs`, and it can't have dependencies. Commands whose toolchain is missing (swift.org's Swift, `v`, `elixir`, `gleam`) are left out of the disk. The Makefile's "system commands" section has the details, including how to add another language.

`ssh [-p port] user@host [command]` logs in to another computer with a password (OpenSSH servers work out of the box: curve25519-sha256, ssh-ed25519 host keys, aes256-gcm@openssh.com), or runs one command there. It works a line at a time (it doesn't ask the server for a terminal yet): each line typed goes to the remote shell and the output comes back with escape codes stripped, so full-screen programs like vim don't work through it, though the Terminal itself could show them; `~.` on its own disconnects. Host keys are remembered in `/.kos/ssh/known_hosts`, and a changed one is refused. X25519 and Ed25519 are in the libc's `crypto.c`, alongside the kernel's hashes and ciphers.

`sshd` (`userspace/cmd/sshd.c`) is the other end: an SSH server, so you can log in to KOS. Start it as root (`su`, then `bg sshd [-p port]`); it serves on port 22 or the one given, and keeps running when you log out of KOS. You log in with a KOS account's name and password (three wrong ones disconnect you), and the session acts as that user, while sshd itself stays root (programs root starts may change who they act as: `set_uid`). The Ed25519 host key is made the first time, in `/.kos/ssh/sshd_host_key`, and its fingerprint goes in `/.kos/ssh/sshd.log`, where sshd notes connections and logins (a `bg` program's output is thrown away); only root can read `/.kos/ssh`. A session runs `/bin/sh` (dash) as that user, in their home folder, with `user@kos:folder$` as its prompt. When the client asks for a terminal (as `ssh host` does), the shell gets a pseudo-terminal of its own, so line editing, Ctrl+C (which interrupts the foreground program, not the shell), and programs that read the keyboard raw, like `vi`, work as on the console, at the client's window size. `ssh host command` runs `sh -c command` with its stdin, stdout and stderr on pipes, so `cat file | ssh host 'wc'` works and errors come back as stderr; the exit status comes back too. When a client disconnects, everything its session left running gets SIGHUP. Each connection gets its own copy of sshd (`fork`), so several people can be logged in at once (a client gets 60 seconds to log in). Under QEMU, forward a port to it, e.g. `make run-gui FWD="tcp::2222-:22"` and `ssh -p 2222 me@localhost`.

`ksh` (`userspace/cmd/ksh.c`) is a second shell, a C program in its own Shell window: type `ksh` in the Terminal. It has its own builtins (`ls`, `cd`, `cat`, `echo`, `alias`, `jobs`, ...), chains commands with `;`, `&&`, `||` and `&`, and has variables (`$X`, `$?`), quotes, `*` globs, history, Tab completion and scripts (`source file`; `/.kshrc` runs at the start). Programs it runs print in the Shell window and get the lines typed there as input (Ctrl+D ends it, Ctrl+C the program), and it has pipes and redirection: `ls /bin | grep sh`, `grep KOS notes.txt | wc`, `wc < notes.txt`, `uname -a > out.txt`, `>> log.txt`, `2> errors.txt`, `2>&1`. `$?` is the last command's exit status, and `&&` / `||` go by it. `help` in it lists everything.

`audio <file>` (`userspace/cmd/audio.c`) is an audio analyzer in its own window, with three tabs (1, 2, 3 or Tab): the waveform (each channel's peaks, with the RMS inside), a spectrogram in magma colors (0 to -100 dB) and the frequency spectrum (Welch-averaged, with the loudest peak and its note). It reads WAV (8/16/24/32-bit PCM, float, mu-law, A-law, IMA ADPCM), AIFF / AIFF-C and Sun `.au`; compressed formats (MP3, FLAC, Ogg) aren't supported yet. The mouse wheel zooms, right-drag scrolls, left-drag selects a stretch (the spectrum then shows only it, and `z` zooms to it), `0` shows everything, `[` / `]` change the FFT size and `l` switches the frequency axis between linear and log. Hovering shows the time, value, frequency, note and dB under the pointer. Space plays the selection (or from the left of the view) with a moving playhead: it writes a 16-bit mono copy to `/.kos/audio/play.wav` for `play_file`, so it's limited to three minutes and 8-192 kHz.

`files` (`userspace/cmd/files.c`) is a file explorer in its own Files window: `files [folder]` in the Terminal. Click a file to preview it (text, or hex for binaries); double-click or Enter opens a folder, runs a program or opens a text file in `edit`. Backspace (or the Up button) goes up, Delete deletes after a `y`, `n` makes a folder, `r` reloads and a letter jumps to the next name starting with it.

`vi [+N | +/pattern] [file]` (`userspace/cmd/vi.cpp`, in C++) is vi, in the Terminal (or over ssh): normal mode's moves (`w b e`, `f t ; ,`, `/ ? n N * #`, `%`, `{ }`, marks...), operators with any move or text object (`dw`, `c3w`, `ci(`, `da"`, `yap`, `>j`, `gUiw`), visual mode (`v`, `V`), registers (`"a`, appending with `"A`), counts, `.` to repeat, `u` and Ctrl+R with no limit, macros (`qa`...`q`, `@a`), Ctrl+A / Ctrl+X, and ex commands with ranges (`:w`, `:q`, `:e`, `:r`, `:%s/pat/rep/g` with `\1` and `&`, `:g/pat/d`, `:v`, `:m`, `:t`, `:norm`, `:set nu ai ic et ts= sw=`). Patterns are POSIX basic regular expressions, with `\<`, `\>`, `\+`, `\?` and `\|`. It redraws only the lines that change. The top of `vi.cpp` lists every command. With its input not a terminal it reads keys from it, as a script, which is how `make test` checks it.

`edit` (`userspace/cmd/edit.c`) is a text editor in its own window: `edit [file]` (a new file is made when you save). Click to place the cursor, drag or double-click to select, scroll with the wheel. Ctrl+S saves, Ctrl+F finds (Enter again for the next match), Ctrl+G goes to a line, Ctrl+Z / Ctrl+Y undo and redo, Ctrl+A selects all, Ctrl+X / Ctrl+C / Ctrl+V cut, copy and paste (the whole line when nothing is selected) through the desktop's clipboard, so text moves between it and the Terminal, the Browser and other windows, and Ctrl+Q quits, asking first about unsaved changes.

`clip` (`userspace/cmd/clip.c`) is that clipboard in the shell, like macOS's `pbcopy` and `pbpaste`: `clip` prints it, `clip some words` copies them, `ls | clip -i` copies its input and `clip -c` empties it. `notify [-u] title [body...]` (`userspace/cmd/notify.c`) puts up a notification, like Linux's `notify-send` (`-u`: stays until clicked), say at the end of something long. Programs' canvas windows get Ctrl+letter as 1-26 (`CANVAS_CTRL('s')`) and the mouse wheel as `CANVAS_SCROLL`.

### Ports

`ports/` holds software from elsewhere, built unchanged against KOS's C library, as the yardstick for how much of POSIX and standard C it has. Each folder's `KOS.md` says where it came from. The first is Lua 5.4.7 (`ports/lua/`): `lua script.lua` runs a script. Strings, tables, coroutines, `io` files, `os.time`/`os.date`, the whole `math` library and `os.execute` (through `/bin/sh -c`) work; `io.popen` is left out by Lua's plain-C configuration.

libffi 3.8.3 (`ports/libffi/`) calls C functions whose types are only known at run time, and makes closures (C function pointers to code made at run time): `/.kos/lib/libffi.dylib`, with `ffi.h` in `/.kos/include`, and one KOS patch so closures live in executable `mmap`'d memory. `/programs/ffi_demo` tries it.

Capstone 5.0.9 (`ports/capstone/`), unchanged and cut down to its AArch64 disassembler, is `/.kos/lib/libcapstone.dylib`, with its headers in `/.kos/include/capstone`. `disasm` uses it to show the instructions in a program, library or object file, since `tcc` can't write assembly itself: `tcc -c prog.c && disasm prog.o` shows the code with the calls and addresses the linker will fill in (`R_AARCH64_CALL26 printf`), `disasm /bin/ls.elf.b64` a program (base64 too), with calls named (`bl 0x11230 <exit@plt>`), `-s NAME` one section, `-r` raw code, and `disasm -x d65f03c0` instruction words.

zlib 1.3.1 (`ports/zlib/`) is the second library after the C library: `/.kos/lib/libz.dylib`, with `zlib.h` in `/.kos/include`. `pkg` uses it to unpack packages; link it with `build/libz.dylib` (see `CMD_LIBS_<name>` in the Makefile).

Erlang/OTP 29.2 (`ports/otp/`) runs on KOS: BEAM with its JIT (BeamAsm), with `kernel`, `stdlib` and `compiler`. It isn't built by default. `make otp` cross-compiles its runtime (it needs Erlang/OTP 29.2 and GNU make 4 on the Mac: see `ports/otp/KOS.md`), and then `make disk` puts `/otp` and `/bin/erl` on the disk. `erl` starts Erlang's shell, and `erl -noshell -eval io:format("hi~n"),halt().` runs Erlang code. With Elixir installed on the Mac too, `make otp` adds Elixir 1.20: `elixir -e IO.puts(1+1)` and `iex`. Under emulation, Erlang takes about 0.25s and Elixir 0.6s.

OpenJDK 27 (`ports/openjdk/`) runs on KOS too: HotSpot's server VM, with its C1 and C2 JITs compiling hot code to AArch64 machine code at run time, headless. Its modules (`MODULES` in `ports/openjdk/build.sh`) are `java.base`, javac's, and the all-Java ones programs commonly use: `java.net.http` (`HttpClient`, HTTPS and HTTP/2 included), `java.logging`, `java.xml`, `java.sql` (the JDBC API), `java.naming`, `java.scripting`, `jdk.httpserver` (`com.sun.net.httpserver`) and `jdk.unsupported` (`sun.misc.Unsafe`). Not `java.desktop` (AWT, Swing), `java.management` or `java.prefs`, which need native code ported. `make openjdk` cross-compiles it (it needs JDK 27.0.1.1 and GNU make 4 on the Mac, and takes about an hour the first time: see `ports/openjdk/KOS.md`), and then `make disk` puts `/jdk`, `/bin/java` and `/bin/javac` on the disk. `java -version`, `javac -d classes Main.java`, `java -cp <folder> Main`, `java Main.java` and `java -jar app.jar` work. Compiled code runs about 15–20 times faster than interpreted (`-Xint`), close to the Mac's own JVM. `java -cp /jdk/demo JavaDemo` runs the test program (threads, files, exceptions, sockets on loopback through a Selector).

### In C++

A `.cpp` file in `userspace/prog/` (a program) or `userspace/cmd/` (a command) is C++23, with the whole standard library: LLVM's libc++, libc++abi and libunwind (`ports/libcxx`), as `/.kos/lib/libc++.dylib`, `libc++abi.dylib` and `libunwind.dylib`. Exceptions, RTTI, static constructors and destructors, thread-safe statics, `std::thread` and the rest of `<mutex>`/`<condition_variable>`, iostreams and `<fstream>`, `std::format`, `<regex>`, `<filesystem>`, `<chrono>`, `std::random_device` and wide characters (`std::wstring`, `std::wcout`, which writes UTF-8) all work; `/programs/cxx_demo` tries them (`make test` runs it). Only the "C" locale exists (in UTF-8).

To build C++ for KOS elsewhere, compile against `build/cxx/include` (made by `make cxx`) like the Makefile's `USER_CXX`, and link `USER_CXXLIBS`. KOS has no C++ compiler of its own (`tcc` is C only). `ports/libcxx/KOS.md` says what the C library and kernel gained for it.

### In Swift

Programs can be written in Swift, with [Embedded Swift](https://www.swift.org/documentation/embedded/) (Swift without its runtime, for machines with no OS underneath). That needs the swift.org toolchain (`swiftly install latest`): Xcode's has no Embedded standard library for KOS's target. Without it, `make disk` leaves the Swift programs out.

Each folder in `userspace/swift/` is a program in `/bin`, named after the folder; its `.swift` files are built together, starting at the type marked `@main`:

```swift
import KOSFoundation

@main struct Greet {
    static func main() {
        let args = ProcessInfo.processInfo.arguments
        let names = (try? FileManager.default.contentsOfDirectory(atPath: "/")) ?? []
        print("hello \(args.count > 1 ? args[1] : "there"): / has \(names.count) things")
    }
}
```

The APIs come as frameworks, after macOS's: each folder in `userspace/frameworks/` with a `Sources/` is one, built into `build/frameworks/<Name>.framework` (its `.swiftmodule` and a `lib<Name>.a`). Programs link a framework's code in (Embedded Swift specialises generics into the program anyway), and the C library dynamically, like C programs. The first is **KOSFoundation**: `Data`, `FileManager`, `FileHandle`, `ProcessInfo`, `Date`, `Thread.sleep` and String helpers (`components(separatedBy:)`, `replacingOccurrences`, `contains`), with Apple Foundation's names. Like Foundation re-exports Darwin, it re-exports the C library as the module `KOSC` (`userspace/frameworks/KOSC`), so `exit()`, `canvas_open()` and the rest are there too. Embedded Swift leaves out reflection, `Codable`, `any Protocol` values and untyped `throws`, so everything that can fail throws one type: `throws(KOSError)`. `swiftcheck` tries each part of it on KOS (`make test` runs it).

For editor completion, `make swift-lsp` writes `compile_commands.json` for sourcekit-lsp (Zed, VS Code): run it again after adding or removing a Swift file, and have the editor use the swift.org toolchain's `sourcekit-lsp` (swiftly's, on the PATH).

### In V

A command in `userspace/cmd/` can be a [V](https://vlang.io) file (`<name>.v`, or a folder of them), with V's standard library: `os.args`, `os.read_file`, `strings`, `math`... `v` turns it into C, which is built against KOS's C library plus `userspace/v/` (what V's C wants that the libc lacks: `v3_gettid`). It runs without a garbage collector (`-gc none`): memory goes back when the program exits. `v` must be on the PATH (or give `V=`); without it, `make disk` leaves the V commands out. `userspace/cmd/seq.v` is the first: `seq [-s sep] [first [step]] last`.

A command can also be an Elixir file (`<name>.ex`, or a folder of them) with a module that has `main(args)`. `args` is a list of strings, and an integer result is the exit status. `make disk` compiles it with this computer's `elixir` to BEAM bytecode: every module, packed into `/bin/<name>.beams` (by `ports/otp/elixir_cmd.exs`). Typing its name runs it on Erlang, like any other command, in pipes too: KOS's loader starts a `.beams` file with `/bin/elixir`, which loads its modules and calls `main/1`. It needs `make otp` with Elixir installed. Without `elixir` on the PATH (or with `ELIXIR=`), `make disk` leaves Elixir commands out. `userspace/cmd/freq.ex` is the first: `freq [file]...` counts words, most common first. Under QEMU's emulation an Elixir command takes about 50 seconds to start, mostly Elixir starting up.

A command can be Gleam too (`<name>.gleam`, or a folder of them), with a module that has `pub fn main(args: List(String))`; if it returns an `Int`, that's the exit status. Gleam compiles to BEAM bytecode as well: `make disk` builds it with this computer's `gleam` (`ports/otp/gleam_cmd.sh`, in the project `ports/otp/gleam`, whose `manifest.toml` pins `gleam_stdlib`; the first build downloads it into `~/.cache/gleam`), and packs the command's modules and the stdlib ones it uses into `/bin/<name>.beams`, which KOS runs just like an Elixir command's. A module can't share a name with an Erlang module (`lists.gleam`, say). Without `gleam` on the PATH (or with `GLEAM=`), `make disk` leaves Gleam commands out.

A command can also be Java (`<name>.java`, or a folder of them), Kotlin (`<name>.kt`) or Scala 3 (`<name>.scala`), run on KOS's JVM (`make openjdk`). In Java, one class has `public static void main(String[] args)`; in Kotlin, a file has a top-level `fun main(args: Array<String>)`; in Scala, there's an `@main def`. `System.exit` (`exitProcess`, `sys.exit`) sets the exit status. `make disk` compiles it with this computer's JDK 27 (`JDK_HOME`, Homebrew's `openjdk` by default), `kotlinc` or `scalac`, into `/bin/<name>.jar` (`ports/openjdk/jvm_cmd.sh` finds the main class), and KOS's loader runs a `.jar` as `/bin/java -jar <file> <args>`, in pipes too. Kotlin's and Scala's libraries go in `/.kos/lib/kotlin` and `/.kos/lib/scala` once, for every command in that language. Since they're compiled against the Mac's whole JDK, `make disk` checks each one with `jdeps` and refuses a command that uses a module KOS's `/jdk` lacks (it would otherwise fail on KOS with `NoClassDefFoundError`); add the module to `MODULES` and `make openjdk` again. `userspace/cmd/sort.java` is the Java one, `sort [-r] [-n] [-u] [-f] [file]...`; `uniq.kt` the Kotlin one, `uniq [-c] [-d] [-u] [-i] [file]` (`sort words.txt | uniq -c`); and `json.scala` the Scala one, `json [-c] [-i N] [file]`, which checks JSON and lays it out. No class may be named like the command but for case (a `Json` type in `json.scala`): KOS's disk ignores case, so one class file would replace the other. Each starts a JVM, which takes a moment. Without that JDK, or without `kotlinc` or `scalac` (or with `KOTLINC=` / `SCALAC=`), `make disk` leaves those out.

### In K

K is a small statically typed language compiled to AArch64 by a compiler built into the kernel (`kernel/crates/k/`).

It reads a bit like a stripped-down Rust: a file starts with `module name;`, functions are `fn add(a: u64, b: u64) -> u64 { ... }`, and variables are `let` (immutable) or `mut`, always with a type. The types are the fixed-size integers (`u8`–`u64`, `i8`–`i64`, `usize`, `isize`), `bool`, `char`, string literals, fixed arrays (`u64[4]`) and pointers (`u64 pointer`, with `&x` and `*p`), plus your own `struct`s and `enum`s (matched with `match`). Control flow is `if`/`else`, `while`, `loop`, `break` and `continue`. There's no standard library: after `import kernel;` a program talks to the OS through a handful of built-ins, `kernel.print("...")`, `kernel.write_byte`, `kernel.write_bytes(ptr, len)`, `kernel.read_line`, `kernel.sleep_ms(ms)`, `kernel.dump()` and `kernel.exit(code)`, plus sound with `kernel.snd(hz)`, `kernel.beep()`, `kernel.play("notes")` and `kernel.play_file("file.wav")`, which compile to syscalls. The compiler goes lexer → parser → type checker → IR → AArch64 machine code and packs the result into a KBIN file, which `k run` loads into user memory and runs as an ordinary process, just like a C program.

There are examples in `/k` on the disk (`basic.k`, `h.k`, and `song.k`, which plays a scale and a tune). `k build` writes `out.kbin` to the current folder:

```
kos:/> cd k
kos:/k> cat h.k
kos:/k> k build h.k
kos:/k> k run out.kbin
```

## How it works

- **Boot:** QEMU runs `bootloader.bin` from flash. It copies the kernel (embedded in it) to `0x4020_0000` and starts it. A small assembly stub (`kernel/src/arch/boot.s`) turns on the MMU and jumps into the kernel at its high address, then the boot steps registered with `#[initcall]` run in order and core 0 starts the scheduler. The other cores are started via PSCI.
- **Memory:** the kernel runs in the higher half (`0xFFFF_FF80_0000_0000` + physical) through TTBR1, with separate permissions for code, read-only data and writable data. The low half (TTBR0) is the running program's own address space (see Programs below). The kernel heap (a free-list allocator that merges freed blocks) and the page frames share all the RAM above the kernel, with no fixed split: the heap starts at 32 MiB and grows upward into free memory when it runs out (and shrinks back when the end of it is free again), while page frames, for page tables and programs, are handed out from the top of RAM down. So the Browser can use most of the RAM (2 GiB under QEMU by default), or programs can.
- **Tasks:** each core that runs tasks has its own preemptive round-robin scheduler, with 10 ms time slices: core 0 runs the kernel's tasks (shell, filesystem, network, UI), and cores 3 and 4 run programs, each new one going to whichever has fewer. (Core 1 runs `std::thread` work and core 2 async work, outside any scheduler.) Tasks block on wait queues until an interrupt or another task wakes them, and waking a task on another core sends that core an interrupt (a GIC SGI) so it switches right away. A core sleeps (`wfi`) when nothing is ready, and it's "tickless" while it does: instead of an interrupt every 10 ms, its timer is set for the earliest deadline among its sleeping tasks (at most 1 s away), so an idle core really stays asleep. CPU accounting counts elapsed time in ticks, so idle stretches still add up. (On the Pi, core 0 keeps ticking, because its tick polls the serial port for input.) Every switch saves the full register state, including floating-point/SIMD registers.
- **Drivers:** interrupts come through a GICv2 (a GICv3 under `hvf` and on the Pi). The PL011 UART, virtio-blk and virtio-net raise interrupts; virtio-input provides the keyboard and tablet (and xHCI, with `USB=1` or on the Pi, USB keyboards and mice); the screen is a framebuffer shown through virtio-gpu (2D), or QEMU's ramfb if there's no GPU (`make run-gui DISPLAY_DEV=ramfb`); KOS's own QEMU adds kos-gl, which draws programs' OpenGL with the Mac's GPU (see [3D on the GPU](#3d-on-the-gpu)); the PL031 real-time clock gives the date and time (in UTC, with the host's time zone passed in at boot); random numbers come from ChaCha20, seeded by the CPU's `RNDR` or, on CPUs without it (Apple's, under `hvf`), by virtio-rng.
- **Network:** a network task owns the network device (virtio-net under QEMU, RP1's Ethernet on the Pi) and the smoltcp TCP/IP stack. It configures itself over DHCP and handles DNS lookups, HTTP requests and pings for the rest of the kernel, and TCP connections (outgoing, and incoming through listeners) and UDP sockets for programs, each as a small state machine so they don't block each other. HTTPS runs TLS 1.3 (`embedded-tls`) in a separate `tls` task, keyed by the kernel's random number generator (ChaCha20, seeded and reseeded from the CPU's hardware one, `RNDR`, or from virtio-rng on a CPU without it), with the network task carrying its encrypted bytes.
- **Browser:** pages are rendered by [lighthouse](kernel/crates/lighthouse), a small HTML/CSS engine ported to `no_std`: parse, style, lay out (with word wrapping), then paint into a display list. The Browser keeps only that list and draws just the part in view. It draws images and form fields itself, as boxes lighthouse leaves room for.
- **K-AI:** the `kai` crate (`kernel/crates/kai`) runs the model, a tokenizer and transformer written to match the PyTorch original exactly. `kernel/src/assistant` loads it from the disk and turns what it understood into actions.
- **Desktop:** a compositor in the UI task draws windows into a back buffer and copies only the changed regions to the screen. Each window's contents come from an `App`. Programs talk to it through syscalls.
- **Programs** run in user mode (EL0), each in its own address space (`kernel/src/process.rs`). Its page table is built from page frames as it needs them: its image at `0x5000_0000` (with the dynamic linker below it at `0x4000_0000`, and its libraries in its mmap area), a heap after it whose pages are mapped as it allocates and given back as it frees, and a stack far above that starts at 16 KiB and grows (up to 8 MiB) when the program touches the page below it, with unmapped space in between. So how big a program gets is only limited by free memory, and it only holds what it uses. It can't see the kernel or any other program, and the table's ASID keeps its TLB entries apart, so switching programs needs no TLB flush. Syscalls check every pointer they're handed against the program's memory. A program that touches anything else, or runs an undefined or privileged instruction, gets the signal for it (SIGSEGV, SIGBUS, SIGILL, SIGTRAP) on the thread that did it, with the fault's address and its registers, which its handler can change before carrying on (a JVM's null checks and guard pages work this way); without a handler it's killed, along with its windows, and the kernel carries on. Pages of its `mmap` regions are protected as `mprotect` says (no access, read-only, executable), and programs may clean and invalidate caches themselves, to run code they generated. Up to 255 run at once (one ASID each); `kill` (or End task) marks a program, and it's removed the next time it would run in user mode, never halfway through a syscall.

## Source layout

```
bootloader/            first-stage loader: copies the kernel to 0x4020_0000, parks secondary cores
kernel/
  linker.ld            higher-half layout + linker sections for initcalls and syscalls
  crates/kos-derive/   #[initcall], #[syscall], const_assert! proc macros
  crates/lighthouse/   HTML/CSS rendering engine (no_std port), used by the Browser
  crates/kai/          K-AI's tokenizer and model inference (no_std)
  crates/embedded-tls/ TLS 1.3 client (vendored), for HTTPS
  crates/rust_h264/    H.264 video decoder (vendored), for video playback (ui/video.rs)
  crates/k/            the K compiler (lexer → parser → typecheck → IR → AArch64 → KBIN)
  src/
    main.rs            rust_main: run initcalls, start the scheduler
    init/              initcall runner and the boot initcalls (calls.rs)
    arch/              AArch64: boot stub, exception vectors, MMU, GIC, timer, PSCI, secondary cores
    mm/                page frames, address spaces (vm.rs), kernel heap, memory map (layout.rs)
    scheduler/         tasks, trap frame, wait queues, async executor
    syscall.rs         syscall handlers (svc #N)
    process.rs         programs: address spaces, heaps, exit statuses, signals, fork/exec, process groups
    fd.rs              file descriptors: open files, pipes, sockets, the console
    tty.rs, pty.rs     the console's termios; pseudo-terminals and their line discipline
    timers.rs          alarm, setitimer and POSIX timers
    loader/            ELF loading and the program runner task
    drivers/           UART, display (virtio-gpu or ramfb + fw_cfg), virtio (blk, gpu, input, net, snd, kgl, rng), USB (xHCI + HID), RTC, input events, panic screen; the Pi's mailbox, SD card, RP1, Ethernet (gem.rs) and LED
    net/               network task: DHCP, DNS, HTTP client, TLS, ping, NTP, TCP + UDP sockets and loopback (on smoltcp)
    sound/             the one-voice sound system: tones, tunes and their notation, WAV decoding (wav.rs), the task feeding the sound device
    rand/              random numbers (ChaCha20, seeded by RNDR)
    crypto/            hashes, HMAC, AES-GCM for the crypto syscall; Argon2id for passwords (argon.rs)
    users.rs           user accounts (/.kos/users) and permissions
    klog.rs            kernel logging (the LOG filters)
    stats.rs           system-wide counters for the shell's `stats` command
    test/              the in-kernel test suite (make test)
    assistant/         K-AI: loading the model, its tools, confirmations
    filesys/           fs_task server, FAT and SimpleFS backends
    shell/             the shell: line input, commands
    settings.rs        global settings (/.kos/settings) and the `settings` command
    ui/                compositor + window manager (wm.rs: windows, taskbar, Alt+Tab, notifications), apps/, drawing (gfx.rs), TrueType fonts (font.rs), the clipboard (window.rs), notifications (notify.rs), console mirror
    std/               in-kernel std: locks, Rc/RefCell, hash map, channels, threads, io::{Read, Write}, net::{TcpStream, TcpListener, UdpSocket}
userspace/
  libc/                the C library: standard C, POSIX, and KOS's own (sys.h, canvas.h, gl.h...); libc.a and libc.dylib (README.md is the index)
  ld/                  the dynamic linker, /.kos/lib/ld.so: loads libraries, relocates, dlopen
  prog/                programs; every .c / .s file here is built and put on the disk (lib/: their libraries)
  cmd/                 system commands, in /bin (pkg/: the package manager)
  swift/               Swift programs, one per folder, in /bin
  frameworks/          Swift frameworks (KOSFoundation) and the C library as a Swift module (KOSC)
  tcc/                 test programs built by tcc (make tcc-progs)
  v/                   what V's generated C needs beyond the libc
games/                 games, one per folder, in /games (C, or Rust with a Cargo.toml)
ports/dash/            dash 0.5.12, unchanged, as /bin/sh (system, popen, sh -c)
ports/lua/             Lua 5.4.7, unchanged, as /bin/lua
ports/zlib/            zlib 1.3.1, unchanged, as /.kos/lib/libz.dylib
ports/libffi/          libffi 3.8.3 (AArch64), as /.kos/lib/libffi.dylib
ports/capstone/        Capstone 5.0.9 (AArch64 only), as /.kos/lib/libcapstone.dylib, for /bin/disasm
ports/libcxx/          LLVM 21's libc++, libc++abi and libunwind, as /.kos/lib/libc++.dylib and friends
ports/otp/             Erlang/OTP 29.2: build script, /bin/erl launcher (make otp), Elixir and Gleam commands' compilers and runner (elixir_cmd.exs, gleam_cmd.sh + gleam/ + pack_beams.escript, kos_cmd.erl)
ports/openjdk/         OpenJDK 27 (server VM with C1/C2 JITs; java.base and javac): build script, compiler wrappers, patches, /bin/java and /bin/javac launchers, JavaDemo (make openjdk)
disk/                  files that go on disk.img
tools/mkdisk/          host tool that builds disk.img (and puts files into an existing one)
tools/pkg/             kos-pkg: builds and signs the package repository, installs packages into disk images; packages.spec
tools/assistant/       K-AI's training: intents, data generator, model, tests, export
tools/digitclass/      training for Paint's handwritten-digit reader
tools/kos-cc/          builds KOS programs from anywhere on the Mac
tools/kos-wavtomml/    host tool: guesses the notes in a WAV file and prints them as MML
tools/tinycc/          TinyCC, vendored: the cross compiler for tcc-libs, and /bin/tcc on KOS
tools/lldb/            lldb helpers (kos.py) for make lldb
tools/pi5/             the Raspberry Pi 5's config.txt
tools/package_app.py   make package's KOS.app builder (make_icon.py draws its icon)
tools/qemu/            QEMU 11.1.1, vendored (minus roms/), with KOS's kos-gl device (hw/display/kos-gl.c)
tools/kos-hlslc/       the HLSL compiler kos-gl runs: HLSL → SPIR-V (glslang) → GLSL (SPIRV-Cross)
tools/glslang/         glslang 16.6.0, vendored (minus its tests)
tools/spirv-cross/     SPIRV-Cross vulkan-sdk-1.4.363.0, vendored (minus its tests)
```
