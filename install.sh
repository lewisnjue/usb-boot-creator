#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────
#  USB Boot Creator — Installer
#  Installs the binary, icon, .desktop entry, and polkit policy
#  so the app appears in your launcher like any native app.
# ─────────────────────────────────────────────────────────────
set -e

# ── Colours ──
RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'
CYAN='\033[0;36m'; BOLD='\033[1m'; NC='\033[0m'

info()    { echo -e "${CYAN}  →${NC}  $*"; }
success() { echo -e "${GREEN}  ✔${NC}  $*"; }
warn()    { echo -e "${YELLOW}  ⚠${NC}  $*"; }
error()   { echo -e "${RED}  ✘${NC}  $*"; exit 1; }
header()  { echo -e "\n${BOLD}$*${NC}"; echo "  $(printf '─%.0s' {1..50})"; }

# ── Root check ──
if [[ $EUID -ne 0 ]]; then
    echo -e "${YELLOW}This installer needs root privileges.${NC}"
    exec sudo "$0" "$@"
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

header "⚡ USB Boot Creator — Installer"

# ── 1. Build ──
header "Step 1 · Building"
cd "$SCRIPT_DIR"

if ! command -v pkg-config &>/dev/null || ! pkg-config --exists gtk+-3.0; then
    info "Installing build dependencies…"
    apt-get install -y build-essential libgtk-3-dev policykit-1 librsvg2-bin &>/dev/null
    success "Dependencies installed."
fi

make clean && make
success "Build complete."

# ── 2. Install binary ──
header "Step 2 · Installing binary"
install -m 755 usb_creator /usr/local/bin/usb_creator
success "Binary → /usr/local/bin/usb_creator"

# ── 3. Install icon ──
header "Step 3 · Installing icon"

# Install SVG as scalable icon
install -d /usr/share/icons/hicolor/scalable/apps
install -m 644 usb_creator.svg /usr/share/icons/hicolor/scalable/apps/usb_creator.svg
success "SVG icon → /usr/share/icons/hicolor/scalable/apps/"

# Also render PNG sizes (48, 64, 128, 256) if rsvg-convert is available
if command -v rsvg-convert &>/dev/null; then
    for SIZE in 48 64 128 256; do
        install -d /usr/share/icons/hicolor/${SIZE}x${SIZE}/apps
        rsvg-convert -w $SIZE -h $SIZE usb_creator.svg \
            -o /usr/share/icons/hicolor/${SIZE}x${SIZE}/apps/usb_creator.png
        success "PNG icon ${SIZE}×${SIZE} → /usr/share/icons/hicolor/${SIZE}x${SIZE}/apps/"
    done
elif command -v convert &>/dev/null; then
    for SIZE in 48 64 128 256; do
        install -d /usr/share/icons/hicolor/${SIZE}x${SIZE}/apps
        convert -background none -resize ${SIZE}x${SIZE} usb_creator.svg \
            /usr/share/icons/hicolor/${SIZE}x${SIZE}/apps/usb_creator.png 2>/dev/null || true
    done
    success "PNG icons rendered via ImageMagick."
else
    warn "rsvg-convert/convert not found — only SVG icon installed (still works on most DEs)."
fi

# Update icon cache
if command -v gtk-update-icon-cache &>/dev/null; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor &>/dev/null || true
    success "Icon cache updated."
fi

# ── 4. Install .desktop entry ──
header "Step 4 · Registering app launcher entry"
install -m 644 usb_creator.desktop /usr/share/applications/usb_creator.desktop

# Update desktop database
if command -v update-desktop-database &>/dev/null; then
    update-desktop-database /usr/share/applications &>/dev/null || true
fi
success ".desktop entry → /usr/share/applications/usb_creator.desktop"

# ── 5. Install polkit policy ──
header "Step 5 · Installing polkit policy"
if [ -d /usr/share/polkit-1/actions ]; then
    install -m 644 io.github.usb-creator.policy \
        /usr/share/polkit-1/actions/io.github.usb-creator.policy
    success "Polkit policy installed — app will prompt for password on write."
else
    warn "Polkit actions directory not found — app will need sudo to write."
fi

# ── 6. MIME type association ──
header "Step 6 · Registering MIME type (optional)"
if command -v xdg-mime &>/dev/null; then
    xdg-mime default usb_creator.desktop application/x-cd-image 2>/dev/null || true
    xdg-mime default usb_creator.desktop application/x-iso9660-image 2>/dev/null || true
    success "ISO files will open with USB Boot Creator by default."
fi

# ── Done ──
echo ""
echo -e "${GREEN}${BOLD}  ✔  Installation complete!${NC}"
echo ""
echo -e "  ${CYAN}Launch from:${NC}"
echo -e "    • Your app launcher / Activities (search 'USB Boot Creator')"
echo -e "    • Terminal: ${BOLD}usb_creator${NC}"
echo -e "    • Or right-click an .iso file → Open With → USB Boot Creator"
echo ""
echo -e "  ${YELLOW}To uninstall:${NC}  sudo ./uninstall.sh"
echo ""
