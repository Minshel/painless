#!/bin/sh
set -eu

# Colors (red + white palette; disabled if stdout is not a TTY or NO_COLOR is set)
if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then
    C_RESET="$(printf '\033[0m')"
    C_BOLD="$(printf '\033[1;37m')"
    C_DIM="$(printf '\033[37m')"
    C_CYAN="$(printf '\033[1;31m')"
    C_GREEN="$(printf '\033[1;37m')"
    C_YELLOW="$(printf '\033[1;31m')"
    C_RED="$(printf '\033[1;31m')"
    C_MAGENTA="$(printf '\033[1;31m')"
else
    C_RESET="" C_BOLD="" C_DIM="" C_CYAN="" C_GREEN="" C_YELLOW="" C_RED="" C_MAGENTA=""
fi

ok()   { printf "  %s✔%s %s\n" "$C_GREEN" "$C_RESET" "$1"; }
warn() { printf "  %s!%s %s\n" "$C_YELLOW" "$C_RESET" "$1"; }
err()  { printf "  %s✖%s %s\n" "$C_RED" "$C_RESET" "$1" >&2; }

banner() {
    printf "    %s              _        %s _               %s\n" "$C_RED" "$C_BOLD" "$C_RESET"
    printf "    %s _ __   __ _ (_) _ __  %s| | ___  ___ ___ %s\n" "$C_RED" "$C_BOLD" "$C_RESET"
    printf "    %s| '_ \\ / _\` || || '_ \\ %s| |/ _ \\/ __/ __|%s\n" "$C_RED" "$C_BOLD" "$C_RESET"
    printf "    %s| |_) | (_| || || | | |%s| |  __/\\__ \\__ \\%s\n" "$C_RED" "$C_BOLD" "$C_RESET"
    printf "    %s| .__/ \\__,_||_||_| |_|%s|_|\\___||___/___/%s\n" "$C_RED" "$C_BOLD" "$C_RESET"
    printf "    %s|_|                    %s                 %s\n" "$C_RED" "$C_BOLD" "$C_RESET"
    printf "    %spainless shell installer%s\n\n" "$C_BOLD" "$C_RESET"
}

get_priv_cmd() {
    if [ "$(id -u)" -eq 0 ]; then
        printf '%s' ""
    elif command -v sudo >/dev/null 2>&1; then
        printf '%s' "sudo"
    elif command -v doas >/dev/null 2>&1; then
        printf '%s' "doas"
    else
        printf '%s' "MISSING"
    fi
}

# Run a command with an animated spinner
run_step() {
    label="$1"
    shift
    log="$(mktemp /tmp/painless_install.XXXXXX)"

    "$@" >"$log" 2>&1 &
    pid=$!

    i=0
    if [ -t 1 ]; then
        while kill -0 "$pid" 2>/dev/null; do
            case $((i % 10)) in
                0) sp='⠋' ;; 1) sp='⠙' ;; 2) sp='⠹' ;; 3) sp='⠸' ;; 4) sp='⠼' ;;
                5) sp='⠴' ;; 6) sp='⠦' ;; 7) sp='⠧' ;; 8) sp='⠇' ;; 9) sp='⠏' ;;
            esac
            printf "\r  %s%s%s %s" "$C_MAGENTA" "$sp" "$C_RESET" "$label"
            i=$((i + 1))
            sleep 0.08
        done
    fi

    if wait "$pid"; then
        if [ -t 1 ]; then
            printf "\r\033[2K"
        fi
        ok "$label"
        rm -f "$log"
        return 0
    else
        if [ -t 1 ]; then
            printf "\r\033[2K"
        fi
        err "$label failed!"
        printf "%s--- output ---%s\n" "$C_DIM" "$C_RESET" >&2
        cat "$log" >&2
        rm -f "$log"
        return 1
    fi
}

# Detect OS / Linux distribution
detect_os() {
    OS_NAME="Unknown"
    OS_ID="unknown"
    OS_LIKE=""

    uname_s="$(uname -s 2>/dev/null || printf 'unknown')"
    case "$uname_s" in
        FreeBSD|OpenBSD|NetBSD|DragonFly|Darwin)
            OS_NAME="$uname_s"
            OS_ID="$(printf '%s' "$uname_s" | tr '[:upper:]' '[:lower:]')"
            ;;
        Linux)
            if [ -r /etc/os-release ]; then
                # shellcheck disable=SC1091
                . /etc/os-release
                OS_NAME="${PRETTY_NAME:-${NAME:-Linux}}"
                OS_ID="${ID:-linux}"
                OS_LIKE="${ID_LIKE:-}"
            else
                OS_NAME="Linux"
                OS_ID="linux"
            fi
            ;;
        *)
            OS_NAME="$uname_s"
            OS_ID="unknown"
            ;;
    esac
}

# Select BSD make command (bmake on Linux, make/bmake on BSD)
MAKE_CMD="bmake"
resolve_make_cmd() {
    if command -v bmake >/dev/null 2>&1; then
        MAKE_CMD="bmake"
        return 0
    fi
    case "$OS_ID" in
        freebsd|openbsd|netbsd|dragonfly)
            if command -v make >/dev/null 2>&1; then
                MAKE_CMD="make"
                return 0
            fi
            ;;
    esac
    return 1
}

install_deps() {
    priv="$(get_priv_cmd)"
    if [ "$priv" = "MISSING" ]; then
        err "Not root and neither sudo nor doas is installed. Please install bmake and clang manually."
        exit 1
    fi
    if [ -n "$priv" ]; then
        printf "  %s→%s Requesting privileges via %s to install dependencies...\n" "$C_DIM" "$C_RESET" "$priv"
        if [ "$priv" = "sudo" ]; then
            sudo -v
        fi
    fi

    case "$OS_ID" in
        void)
            if ldd /bin/sh 2>/dev/null | grep -qi musl; then
                run_step "Installing dependencies (xbps: musl)" $priv xbps-install -Sy bmake clang musl-devel
            else
                run_step "Installing dependencies (xbps)" $priv xbps-install -Sy bmake clang glibc-devel
            fi
            ;;
        debian|ubuntu|linuxmint|pop|kali|raspbian|elementary|zorin)
            run_step "Updating apt package index" $priv apt-get update -qq
            run_step "Installing dependencies (apt)" $priv apt-get install -y bmake clang libc6-dev
            ;;
        fedora|rhel|centos|almalinux|rocky|nobara)
            run_step "Installing dependencies (dnf)" $priv dnf install -y bmake clang glibc-devel
            ;;
        arch|manjaro|endeavouros|artix|garuda|cachyos)
            run_step "Installing dependencies (pacman)" $priv pacman -Sy --needed --noconfirm bmake clang
            ;;
        opensuse*|sles)
            run_step "Installing dependencies (zypper)" $priv zypper --non-interactive install bmake clang glibc-devel
            ;;
        alpine)
            run_step "Installing dependencies (apk)" $priv apk add --no-cache bmake clang musl-dev
            ;;
        gentoo)
            run_step "Installing dependencies (emerge)" $priv emerge --noreplace sys-devel/bmake llvm-core/clang
            ;;
        nixos)
            warn "NixOS detected — run inside: nix-shell -p bmake clang"
            exit 1
            ;;
        freebsd)
            run_step "Installing dependencies (pkg)" $priv pkg install -y bmake
            ;;
        dragonfly)
            run_step "Installing dependencies (pkg)" $priv pkg install -y bmake llvm
            ;;
        openbsd)
            run_step "Installing dependencies (pkg_add)" $priv pkg_add bmake
            ;;
        netbsd)
            run_step "Installing dependencies (pkg_add)" $priv pkg_add bmake clang
            ;;
        darwin)
            if command -v brew >/dev/null 2>&1; then
                run_step "Installing dependencies (brew)" brew install bmake
            else
                err "Homebrew not found. Install Xcode CLT (xcode-select --install) and bmake."
                exit 1
            fi
            ;;
        *)
            # Fallback via ID_LIKE
            case " $OS_LIKE " in
                *" debian "*|*" ubuntu "*)
                    run_step "Updating apt package index" $priv apt-get update -qq
                    run_step "Installing dependencies (apt)" $priv apt-get install -y bmake clang libc6-dev
                    ;;
                *" fedora "*|*" rhel "*)
                    run_step "Installing dependencies (dnf)" $priv dnf install -y bmake clang glibc-devel
                    ;;
                *" arch "*)
                    run_step "Installing dependencies (pacman)" $priv pacman -Sy --needed --noconfirm bmake clang
                    ;;
                *" suse "*)
                    run_step "Installing dependencies (zypper)" $priv zypper --non-interactive install bmake clang glibc-devel
                    ;;
                *)
                    err "Unsupported OS/distro ($OS_NAME). Please install bmake and clang manually."
                    exit 1
                    ;;
            esac
            ;;
    esac
}

do_install() {
    detect_os

    printf "%s[1/3]%s Checking system & dependencies\n" "$C_BOLD" "$C_RESET"
    ok "Detected ${C_RED}${OS_NAME}${C_RESET}"

    need_deps=0
    if resolve_make_cmd; then
        ok "Found ${MAKE_CMD}"
    else
        warn "Missing bmake"
        need_deps=1
    fi

    if command -v clang >/dev/null 2>&1; then
        ok "Found clang"
    else
        warn "Missing clang"
        need_deps=1
    fi

    if [ "$need_deps" -eq 1 ]; then
        install_deps
        if ! resolve_make_cmd || ! command -v clang >/dev/null 2>&1; then
            err "Dependencies still missing after installation."
            exit 1
        fi
    fi
    printf "\n"

    printf "%s[2/3]%s Building binaries\n" "$C_BOLD" "$C_RESET"
    run_step "Cleaning previous build" "$MAKE_CMD" clean
    run_step "Compiling painless & psl" "$MAKE_CMD"

    if [ ! -x ./painless ] || [ ! -x ./psl ]; then
        err "Build completed but binaries are missing."
        exit 1
    fi

    ver="$(./painless --version 2>/dev/null || printf 'painless')"
    ok "Built ${C_RED}${ver}${C_RESET} and ${C_RED}psl${C_RESET}"
    printf "\n"

    printf "%s[3/3]%s Installation\n" "$C_BOLD" "$C_RESET"
    printf "  %s?%s Install ${C_BOLD}painless${C_RESET} and ${C_BOLD}psl${C_RESET} to ${C_RED}/usr/bin${C_RESET}? [yes/no]: " "$C_RED" "$C_RESET"
    IFS= read -r answer || answer="no"

    case "$answer" in
        y|Y|yes|YES|Yes)
            priv="$(get_priv_cmd)"
            if [ "$priv" = "MISSING" ]; then
                err "Not root and neither sudo nor doas is available. Run as root to install to /usr/bin."
                exit 1
            fi
            if [ -n "$priv" ]; then
                printf "  %s→%s Requesting administrator privileges...\n" "$C_DIM" "$C_RESET"
                if [ "$priv" = "sudo" ]; then
                    sudo -v
                fi
            fi

            run_step "Installing painless -> /usr/bin/painless" $priv install -Dm755 ./painless /usr/bin/painless
            run_step "Installing psl -> /usr/bin/psl" $priv install -Dm755 ./psl /usr/bin/psl

            printf "\n  %sDone!%s Installed successfully.\n" "$C_RED" "$C_RESET"
            printf "  %sRun:%s painless   |   psl <script.ps>   |   painless reread\n\n" "$C_DIM" "$C_RESET"
            ;;
        *)
            printf "\n"
            warn "Skipped installing to /usr/bin."
            printf "  %sRun locally:%s ./painless   |   ./psl <script.ps>\n\n" "$C_DIM" "$C_RESET"
            ;;
    esac
}

do_uninstall() {
    printf "%s[Uninstall]%s Remove ${C_BOLD}painless${C_RESET} and ${C_BOLD}psl${C_RESET}\n" "$C_BOLD" "$C_RESET"
    printf "  %s?%s Delete ${C_RED}/usr/bin/painless${C_RESET} and ${C_RED}/usr/bin/psl${C_RESET}? [yes/no]: " "$C_RED" "$C_RESET"
    IFS= read -r confirm || confirm="no"

    case "$confirm" in
        y|Y|yes|YES|Yes)
            priv="$(get_priv_cmd)"
            if [ "$priv" = "MISSING" ]; then
                err "Not root and neither sudo nor doas is available. Run as root to delete from /usr/bin."
                exit 1
            fi
            if [ -n "$priv" ]; then
                printf "  %s→%s Requesting administrator privileges...\n" "$C_DIM" "$C_RESET"
                if [ "$priv" = "sudo" ]; then
                    sudo -v
                fi
            fi

            if [ -e /usr/bin/painless ] || [ -e /usr/bin/psl ]; then
                run_step "Removing /usr/bin/painless and /usr/bin/psl" $priv rm -f /usr/bin/painless /usr/bin/psl
            else
                warn "Not found in /usr/bin (already removed)."
            fi

            printf "  %s?%s Also remove local build files (./build, ./painless, ./psl)? [yes/no]: " "$C_RED" "$C_RESET"
            IFS= read -r clean_local || clean_local="no"
            case "$clean_local" in
                y|Y|yes|YES|Yes)
                    run_step "Removing local build files" rm -rf ./build ./painless ./psl
                    ;;
            esac

            printf "\n  %sDone!%s painless + psl removed.\n\n" "$C_RED" "$C_RESET"
            ;;
        *)
            printf "\n"
            warn "Uninstall cancelled."
            printf "\n"
            ;;
    esac
}

do_update() {
    detect_os

    printf "%s[1/3]%s Checking system & dependencies\n" "$C_BOLD" "$C_RESET"
    ok "Detected ${C_RED}${OS_NAME}${C_RESET}"

    need_deps=0
    if resolve_make_cmd; then
        ok "Found ${MAKE_CMD}"
    else
        warn "Missing bmake"
        need_deps=1
    fi

    if command -v clang >/dev/null 2>&1; then
        ok "Found clang"
    else
        warn "Missing clang"
        need_deps=1
    fi

    if [ "$need_deps" -eq 1 ]; then
        install_deps
        if ! resolve_make_cmd || ! command -v clang >/dev/null 2>&1; then
            err "Dependencies still missing after installation."
            exit 1
        fi
    fi

    old_ver="not installed"
    if [ -x /usr/bin/painless ]; then
        old_ver="$(/usr/bin/painless --version 2>/dev/null || printf 'unknown')"
    fi
    ok "Current /usr/bin version: ${C_DIM}${old_ver}${C_RESET}"
    printf "\n"

    printf "%s[2/3]%s Building & verifying new binaries\n" "$C_BOLD" "$C_RESET"
    if [ -d .git ] && command -v git >/dev/null 2>&1; then
        printf "  %s?%s Pull latest changes from git before building? [yes/no]: " "$C_RED" "$C_RESET"
        IFS= read -r do_pull || do_pull="no"
        case "$do_pull" in
            y|Y|yes|YES|Yes)
                run_step "Pulling latest git changes (ff-only)" git pull --ff-only
                ;;
        esac
    fi

    if ! run_step "Cleaning previous build" "$MAKE_CMD" clean; then
        err "Update aborted. Existing /usr/bin binaries were not modified."
        exit 1
    fi
    if ! run_step "Compiling painless & psl" "$MAKE_CMD"; then
        err "Build failed. Existing /usr/bin binaries were not modified."
        exit 1
    fi

    if [ ! -x ./painless ] || [ ! -x ./psl ]; then
        err "Build completed but binaries are missing. Existing /usr/bin binaries were not modified."
        exit 1
    fi

    if ! run_step "Smoke-testing new painless binary" ./painless -c "echo ok"; then
        err "New painless binary failed smoke test. Existing /usr/bin binaries were not modified."
        exit 1
    fi
    if ! run_step "Smoke-testing new psl binary" ./psl --version; then
        err "New psl binary failed smoke test. Existing /usr/bin binaries were not modified."
        exit 1
    fi

    new_ver="$(./painless --version 2>/dev/null || printf 'painless')"
    ok "Verified ${C_RED}${new_ver}${C_RESET} and ${C_RED}psl${C_RESET}"
    printf "\n"

    printf "%s[3/3]%s Atomic update\n" "$C_BOLD" "$C_RESET"
    priv="$(get_priv_cmd)"
    if [ "$priv" = "MISSING" ]; then
        err "Not root and neither sudo nor doas is available. Run as root to update /usr/bin."
        exit 1
    fi
    if [ -n "$priv" ]; then
        printf "  %s→%s Requesting administrator privileges...\n" "$C_DIM" "$C_RESET"
        if [ "$priv" = "sudo" ]; then
            sudo -v
        fi
    fi

    stage_painless="/usr/bin/.painless.new.$$"
    stage_psl="/usr/bin/.psl.new.$$"

    if ! run_step "Staging painless binary" $priv install -Dm755 ./painless "$stage_painless"; then
        $priv rm -f "$stage_painless" "$stage_psl" 2>/dev/null || true
        err "Update aborted. Existing /usr/bin binaries were not modified."
        exit 1
    fi
    if ! run_step "Staging psl binary" $priv install -Dm755 ./psl "$stage_psl"; then
        $priv rm -f "$stage_painless" "$stage_psl" 2>/dev/null || true
        err "Update aborted. Existing /usr/bin binaries were not modified."
        exit 1
    fi

    if ! run_step "Replacing /usr/bin/painless atomically" $priv mv -f "$stage_painless" /usr/bin/painless; then
        $priv rm -f "$stage_painless" "$stage_psl" 2>/dev/null || true
        err "Failed to replace /usr/bin/painless."
        exit 1
    fi
    if ! run_step "Replacing /usr/bin/psl atomically" $priv mv -f "$stage_psl" /usr/bin/psl; then
        $priv rm -f "$stage_psl" 2>/dev/null || true
        err "Failed to replace /usr/bin/psl."
        exit 1
    fi

    printf "\n  %sDone!%s Updated safely (${C_DIM}%s${C_RESET} → ${C_RED}%s${C_RESET}).\n" "$C_RED" "$C_RESET" "$old_ver" "$new_ver"
    printf "  %sNote:%s Restart running shells or run %sexec%s / %sreread%s to use the updated binary.\n\n" "$C_DIM" "$C_RESET" "$C_BOLD" "$C_RESET" "$C_BOLD" "$C_RESET"
}

banner

printf "  %sWhat would you like to do?%s\n" "$C_BOLD" "$C_RESET"
printf "    %s1)%s Install painless + psl\n" "$C_RED" "$C_RESET"
printf "    %s2)%s Delete  painless + psl\n" "$C_RED" "$C_RESET"
printf "    %s3)%s Update  painless + psl\n\n" "$C_RED" "$C_RESET"
printf "  %s?%s Choice [1/2/3]: " "$C_RED" "$C_RESET"
IFS= read -r choice || choice=""
printf "\n"

case "$choice" in
    1|i|I|install|INSTALL)
        do_install
        ;;
    2|d|D|delete|DELETE|uninstall|UNINSTALL|rm|remove)
        do_uninstall
        ;;
    3|u|U|update|UPDATE)
        do_update
        ;;
    *)
        err "Invalid choice: '${choice}'. Please enter 1 (install), 2 (delete), or 3 (update)."
        exit 1
        ;;
esac
