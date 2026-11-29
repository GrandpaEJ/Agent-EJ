#!/usr/bin/env bash
# tests/sdk.sh - Android SDK and tool discovery shared by test scripts.
# Sourced, never executed.  Bash 3.2 friendly (no associative arrays/mapfile).
#
# The SDK is resolved in this order:
#   1. $ANDROID_HOME
#   2. $ANDROID_SDK_ROOT
#   3. sdk.dir in <repo>/android/local.properties
#   4. $HOME/Android/Sdk (then $HOME/Library/Android/sdk for macOS layouts)

# Print the first usable SDK root.  Returns 1 when none exists.
ej_sdk_root() { # [repo_root]
    local root=${1:-} d prop
    for d in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}"; do
        [ -n "$d" ] && [ -d "$d" ] && { printf '%s\n' "$d"; return 0; }
    done
    if [ -n "$root" ] && [ -f "$root/android/local.properties" ]; then
        prop=$(sed -n 's/^[[:space:]]*sdk\.dir[[:space:]]*=[[:space:]]*//p' \
            "$root/android/local.properties" 2>/dev/null | head -n 1 | tr -d '\r')
        case $prop in
            '') ;;
            *) [ -d "$prop" ] && { printf '%s\n' "$prop"; return 0; } ;;
        esac
    fi
    for d in "${HOME:-}/Android/Sdk" "${HOME:-}/Library/Android/sdk"; do
        [ -n "$d" ] && [ -d "$d" ] && { printf '%s\n' "$d"; return 0; }
    done
    return 1
}

# Print the newest executable `name` under <sdk>/build-tools.  Version sort
# (sort -V) is preferred so 9.0.0 sorts below 34.0.0; plain sort is a fallback.
ej_sdk_tool() { # name [sdk_root]
    local name=$1 sdk=${2:-} best
    [ -n "$sdk" ] || sdk=$(ej_sdk_root) || return 1
    [ -d "$sdk/build-tools" ] || return 1
    best=$(ls -d "$sdk"/build-tools/*/"$name" 2>/dev/null |
        sort -V 2>/dev/null | tail -n 1)
    [ -n "$best" ] ||
        best=$(ls -d "$sdk"/build-tools/*/"$name" 2>/dev/null | sort | tail -n 1)
    [ -n "$best" ] && [ -x "$best" ] || return 1
    printf '%s\n' "$best"
}

# Print the newest <sdk>/platforms/*/android.jar.
ej_sdk_platform_jar() { # [sdk_root]
    local sdk=${1:-} best
    [ -n "$sdk" ] || sdk=$(ej_sdk_root) || return 1
    best=$(ls "$sdk"/platforms/*/android.jar 2>/dev/null |
        sort -V 2>/dev/null | tail -n 1)
    [ -n "$best" ] ||
        best=$(ls "$sdk"/platforms/*/android.jar 2>/dev/null | sort | tail -n 1)
    [ -n "$best" ] || return 1
    printf '%s\n' "$best"
}

# Run a command with a timeout when timeout(1) is available, otherwise run it
# directly.  The per-command limit is EJ_TOOL_TIMEOUT (default 120 seconds).
ej_timeout() { # seconds command...
    local secs=$1
    shift
    if command -v timeout >/dev/null 2>&1; then
        timeout "$secs" "$@"
    else
        "$@"
    fi
}
