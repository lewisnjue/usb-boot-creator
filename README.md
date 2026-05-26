# USB Boot Creator

A lightweight GTK3 desktop application to write ISO/IMG images to USB drives using `dd`.

## What it does

- Detects attached disk devices using `lsblk`
- Lets you choose a target USB drive and source ISO/IMG file
- Writes the image to disk with progress feedback
- Uses `pkexec` when run as normal user, or writes directly if launched as root

## Build

```bash
sudo apt update
sudo apt install build-essential libgtk-3-dev policykit-1
make
```

## Run

```bash
./usb_creator
```

## Install

```bash
sudo ./install.sh
```

This installs:

- `/usr/local/bin/usb_creator`
- `/usr/share/applications/usb_creator.desktop`
- icon resources
- polkit policy for GUI authorization

## Uninstall

```bash
sudo ./uninstall.sh
```

## Notes

- Writing an ISO to a USB drive will erase all data on the selected device.
- Use a valid block device such as `/dev/sdb`, `/dev/sdc`, or `/dev/nvme0n1`.
- If launched from the desktop entry, the app uses `pkexec` for elevated permissions.
