# BTHCI: Bluetooth serial terminal for TI-84 Plus CE + USB dongle

Send `clibs.8xg` and `BTHCI.8xp` to the calculator (needs arTIfiCE on newer OS), exit, plug in
OTG adapter + dongle, run BTHCI. From Android ("Serial Bluetooth Terminal" app, Classic tab) or a
PC, pair with **TI84-BT** (PIN 1234 if asked) and open its serial port. iPhones don't support SPP.

## UB500 only (Realtek; the UB400 needs none of this)
`release/RTLFW.8xv` is prebuilt. To rebuild it, run `make rtlfw` or:

    python3 tools/mkfw.py firmware/rtl8761bu_fw.bin firmware/rtl8761bu_config.bin
    convbin -j bin -k 8xv -i rtlfw.bin -o RTLFW.8xv -n RTLFW

Send `RTLFW.8xv` to the calculator.

Keys: Y= ping, ZOOM clear, GRAPH line ending, ALPHA input mode, ENTER send, MODE quit.
Build: `make` with the CE C toolchain.

## Layout
- `src/bt.c`, `src/bt.h`: Bluetooth stack (HCI, L2CAP, SDP, RFCOMM) and Realtek loader
- `src/main.c`: terminal UI, adapted from github.com/JamesFisher24/ti84-bt-terminal
- `tools/mkfw.py`: packs the Realtek patch and config into `rtlfw.bin`
- `firmware/`: Realtek binaries from Ubuntu's linux-firmware-realtek. No source code is published for them.
- `release/`: ready-to-send calculator files (`clibs.8xg` comes from the original repo)

## TextCE (SMS on the calculator)
- `textce/`: calculator app (`make`). Uses `release/TCFW.8xv`; pair with **TextCE**.
- `phone/`: Android companion (`sh build.sh`). `release/TextCE.apk` is prebuilt.
- Protocol: tab-separated lines. Calculator sends `O id`, `L`, `S id text`; phone sends `LS`, `C`, `LE`, `TS`, `M`, `TE`, `E`.
