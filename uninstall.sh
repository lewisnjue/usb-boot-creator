#!/usr/bin/env bash
# USB Boot Creator — Uninstaller
set -e

RED='\033[0;31m'; GREEN='\033[0;32m'; CYAN='\033[0;36m'; BOLD='\033[1m'; NC='\033[0m'
success() { echo -e "${GREEN}  ✔${NC}  $*"; }
info()    { echo -e "${CYAN}  →${NC}  $*"; }

if [[ $EUID -ne 0 ]]; then
    echo "Needs root — re-running with sudo…"
    exec sudo "$0" "$@"
fi

echo -e "\n${BOLD}⚡ USB Boot Creator — Uninstaller${NC}"
echo "  $(printf '─%.0s' {1..50})"

info "Removing binary…"
rm -f /usr/local/bin/usb_creator
success "Removed /usr/local/bin/usb_creator"

info "Removing icons…"
rm -f /usr/share/icons/hicolor/scalable/apps/usb_creator.svg
for SIZE in 48 64 128 256; do
    rm -f /usr/share/icons/hicolor/${SIZE}x${SIZE}/apps/usb_creator.png
done
gtk-update-icon-cache -f -t /usr/share/icons/hicolor &>/dev/null || true
success "Icons removed."

info "Removing .desktop entry…"
rm -f /usr/share/applications/usb_creator.desktop
update-desktop-database /usr/share/applications &>/dev/null || true
success "Launcher entry removed."

info "Removing polkit policy…"
rm -f /usr/share/polkit-1/actions/io.github.usb-creator.policy
success "Polkit policy removed."

echo ""
echo -e "${GREEN}${BOLD}  ✔  USB Boot Creator uninstalled.${NC}\n"
