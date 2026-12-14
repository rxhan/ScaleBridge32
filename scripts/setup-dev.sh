#!/usr/bin/env bash
# ScaleBridge32 – development environment setup (Linux / macOS)
# Idempotent: safe to run multiple times.
#   ./scripts/setup-dev.sh            install everything
#   ./scripts/setup-dev.sh --verify   additionally build a smoke-test project for all targets
set -euo pipefail

VERIFY=0
[[ "${1:-}" == "--verify" ]] && VERIFY=1

say()  { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m!!\033[0m %s\n' "$*"; }
have() { command -v "$1" >/dev/null 2>&1; }

OS="$(uname -s)"
if [[ $EUID -eq 0 ]]; then
  warn "Do not run this script as root (e.g. after 'su'): PlatformIO would be installed for root."
  warn "Run it as your normal user; it calls sudo itself where needed."
  exit 1
fi
SUDO="sudo"
# sbin tools (usermod, udevadm) are not always in a normal user's PATH on Debian
export PATH="$PATH:/usr/sbin:/sbin"

# ---------------------------------------------------------------- packages
install_pkgs() {
  if [[ "$OS" == "Darwin" ]]; then
    have brew || { warn "Homebrew missing – install from https://brew.sh first"; exit 1; }
    xcode-select -p >/dev/null 2>&1 || xcode-select --install || true
    brew install python pipx git gh clang-format
    return
  fi
  if have apt-get; then
    say "Installing packages via apt (python3-venv, pipx, git, gh, curl, build-essential, clang-format)"
    $SUDO apt-get update -qq
    $SUDO apt-get install -y python3 python3-venv pipx git gh curl build-essential clang-format
  elif have dnf; then
    $SUDO dnf install -y python3 pipx git gh curl gcc-c++ make clang-tools-extra
  elif have pacman; then
    $SUDO pacman -S --needed --noconfirm python python-pipx git github-cli curl base-devel clang
  else
    warn "Unknown package manager – install python3, python3-venv, pipx, git, gh manually."
  fi
}
install_pkgs

# ---------------------------------------------------------------- PlatformIO
say "Installing PlatformIO Core via pipx"
pipx ensurepath >/dev/null 2>&1 || true
export PATH="$HOME/.local/bin:$PATH"
if have pio; then
  pipx upgrade platformio || true
else
  pipx install platformio
fi
pio --version

# ---------------------------------------------------------------- USB access (Linux)
if [[ "$OS" == "Linux" ]]; then
  RULES=/etc/udev/rules.d/99-platformio-udev.rules
  say "Installing PlatformIO udev rules -> $RULES"
  curl -fsSL https://raw.githubusercontent.com/platformio/platformio-core/develop/platformio/assets/system/99-platformio-udev.rules \
    | $SUDO tee "$RULES" >/dev/null
  $SUDO udevadm control --reload-rules
  $SUDO udevadm trigger

  for grp in dialout uucp plugdev; do
    if getent group "$grp" >/dev/null && ! id -nG "$USER" | tr ' ' '\n' | grep -qx "$grp"; then
      say "Adding $USER to group $grp"
      $SUDO usermod -aG "$grp" "$USER"
      NEED_RELOGIN=1
    fi
  done
  [[ "${NEED_RELOGIN:-0}" == 1 ]] && warn "Group membership changed: log out and back in (or reboot) before flashing."
fi

# ---------------------------------------------------------------- verify
if [[ $VERIFY == 1 ]]; then
  TMP="$(mktemp -d)"
  say "Building smoke-test project for esp32, esp32c3, esp32s3 in $TMP"
  mkdir -p "$TMP/src"
  cat > "$TMP/platformio.ini" <<'INI'
[env]
platform = https://github.com/pioarduino/platform-espressif32/releases/download/stable/platform-espressif32.zip
framework = arduino
[env:esp32]
board = esp32dev
[env:esp32c3]
board = esp32-c3-devkitm-1
[env:esp32s3]
board = esp32-s3-devkitc-1
INI
  printf '#include <Arduino.h>\nvoid setup(){Serial.begin(115200);}\nvoid loop(){Serial.println("hello");delay(1000);}\n' > "$TMP/src/main.cpp"
  pio run -d "$TMP"
  rm -rf "$TMP"
fi

say "Connected devices:"
pio device list || true
say "Done."
