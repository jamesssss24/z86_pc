# Codespaces desktop and simulator

This Dev Container provides an XFCE desktop over noVNC so you can run the interactive Verilator/SDL2 PC simulator in a browser. It does not configure or emulate FPGA hardware; Vivado board builds and the Linux image target require the separate FPGA toolchain and hardware workflow described elsewhere in the repository.

## Start a Codespace

Open this repository in GitHub Codespaces and let it build the `.devcontainer` configuration. The workspace initializes the `z86` submodule and starts TigerVNC plus a noVNC proxy automatically. Open the private forwarded port **6080** in the Ports tab; the URL ends in `/vnc.html`.

The VNC server listens only on container localhost (`5901`); only noVNC's web port is forwarded. The desktop has no VNC password because the VNC listener is loopback-only and Codespaces port forwarding is private.

## Run the PC simulator

Open a terminal in the XFCE desktop and run:

```sh
make sim DISK=/path/to/disk.img
```

Replace the path with a disk image available inside the Codespace. The SDL2 simulator window appears in the remote desktop. To build and run the headless RTL integration test instead:

```sh
make test
```

The first simulator build can take a while. Build outputs are stored under `.build/`. The container includes Verilator, NASM, SDL2 development files, Python 3, a C++ compiler, and Make.

## Restart the desktop

If the desktop services need restarting, run:

```sh
bash .devcontainer/start-desktop.sh
```

Check the startup script syntax with:

```sh
bash -n .devcontainer/start-desktop.sh
```
