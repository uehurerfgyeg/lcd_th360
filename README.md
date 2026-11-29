# JONSBO AIO Cooler Display Feeder

Linux userspace tool that sends CPU, GPU, memory, clock, fan, and pump data to a JONSBO AIO cooler HID display (`5131:2007`).

## Requirements

- Linux with `hidraw`
- C++17 compiler
- JONSBO public display device (`5131:2007`)
- Optional: `nvidia-smi` for NVIDIA GPU metrics

## Build

```sh
g++ -O2 -std=c++17 -Wall -Wextra -o jonsbo_hid jonsbo_hid.cpp
```

An Arch Linux package is also provided through `PKGBUILD`.

## Usage

```sh
# Show the matched hidraw device and report descriptor
./jonsbo_hid --info

# Print packets without writing to the device
./jonsbo_hid --dry-run --once

# Run with the default stripped layout
./jonsbo_hid
```

Additional options:

- `--layout raw|strip`
- `--fahrenheit`
- `--mode N`
- `--once`
- `--seconds N`

## Arch Linux installation

```sh
makepkg -si
sudo systemctl enable --now jonsbo-display.service
```

If the device is not accessible after installation, reconnect its USB cable so the udev rule is reapplied.

## License

This project is licensed under the [PolyForm Noncommercial License 1.0.0](LICENSE).
