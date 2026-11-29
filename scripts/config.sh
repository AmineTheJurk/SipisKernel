#!/usr/bin/env bash
# SipisKernel configuration tool: menu | old | generate
set -eu
cd "$(dirname "$0")/.."

CONF=.configcompile
NAMES=(); DEPS=(); DESCS=()
declare -A VAL

while IFS='|' read -r name def dep desc; do
    [[ -z $name || $name == \#* ]] && continue
    NAMES+=("$name"); DEPS+=("$dep"); DESCS+=("$desc")
    VAL[$name]=$def
done < <(tr -d '\r' < scripts/options.list)

load() {
    [[ -f $CONF ]] || return 0
    local key value
    while IFS='=' read -r key value || [[ -n $key ]]; do
        key=${key#CONFIG_}
        value=${value%$'\r'}
        [[ $key =~ ^[A-Z0-9_]+$ && -n ${VAL[$key]+x} ]] || continue
        [[ $value == y || $value == n ]] && VAL[$key]=$value
    done < "$CONF"
}

# Turn off anything whose dependency is off (the list is in dependency order).
resolve() {
    local i dep
    for i in "${!NAMES[@]}"; do
        dep=${DEPS[$i]}
        [[ -n $dep && ${VAL[$dep]} == n ]] && VAL[${NAMES[$i]}]=n
    done
    return 0
}

save() {
    resolve
    {
        echo "# SipisKernel configuration (y = on, n = off)"
        local n
        for n in "${NAMES[@]}"; do echo "CONFIG_$n=${VAL[$n]}"; done
    } > "$CONF.tmp"
    mv "$CONF.tmp" "$CONF"
}

# Only rewrite a generated file when it changes, to avoid needless rebuilds.
update() {
    if cmp -s "$1.new" "$1"; then rm "$1.new"; else mv "$1.new" "$1"; fi
}

generate() {
    mkdir -p include/generated build
    local h=include/generated/config.h mk=build/config.mk n
    : > "$h.new"; : > "$mk.new"
    for n in "${NAMES[@]}"; do
        echo "CONFIG_$n := ${VAL[$n]}" >> "$mk.new"
        if [[ ${VAL[$n]} == y ]]; then echo "#define CONFIG_$n 1" >> "$h.new"; fi
    done
    update "$h"; update "$mk"
}

require_conf() {
    if [[ ! -f $CONF ]]; then
        echo "No $CONF found. Run 'make newconfig' and press S to save." >&2
        exit 1
    fi
}

# Turning an option on also turns on what it depends on.
enable() {
    local i=$1
    VAL[${NAMES[$i]}]=y
    local dep=${DEPS[$i]}
    [[ -n $dep ]] && VAL[$dep]=y
    return 0
}

menu() {
    if [[ ! -t 0 ]]; then echo "newconfig needs an interactive terminal." >&2; exit 1; fi
    load; resolve
    local cur=0 count=${#NAMES[@]} msg="" dirty=0 key rest i mark ptr need
    while true; do
        printf '\033[H\033[2J'
        echo "=== SipisKernel configuration (x86 32-bit) ==="
        echo "Up/Down (or J/K): move   Y: enable   N: disable   S: save   E: exit"
        echo
        for i in "${!NAMES[@]}"; do
            mark=' '; [[ ${VAL[${NAMES[$i]}]} == y ]] && mark='*'
            ptr=' ';  [[ $i -eq $cur ]] && ptr='>'
            need="";  [[ -n ${DEPS[$i]} ]] && need="  (needs ${DEPS[$i]})"
            printf ' %s [%s] %-12s %s%s\n' "$ptr" "$mark" "${NAMES[$i]}" "${DESCS[$i]}" "$need"
        done
        echo
        echo "$msg"
        IFS= read -rsn1 key || break
        msg=""
        if [[ $key == $'\033' ]]; then
            rest=""; read -rsn2 -t 1 rest || true
            case $rest in '[A'|'OA') key=k ;; '[B'|'OB') key=j ;; *) continue ;; esac
        fi
        case $key in
            k|K) cur=$(( (cur + count - 1) % count )) ;;
            j|J) cur=$(( (cur + 1) % count )) ;;
            y|Y) enable "$cur"; dirty=1; cur=$(( (cur + 1) % count )) ;;
            n|N) VAL[${NAMES[$cur]}]=n; resolve; dirty=1; cur=$(( (cur + 1) % count )) ;;
            s|S) save; dirty=0; msg="Saved to $CONF" ;;
            e|E) break ;;
        esac
    done
    if [[ $dirty -eq 1 ]]; then echo "Exited. Unsaved changes were discarded."; else echo "Exited."; fi
}

case ${1:-} in
    menu) menu ;;
    old)
        require_conf; load; save; generate
        echo "Using the existing $CONF:"
        grep '^CONFIG_' "$CONF" | sed 's/^/  /'
        echo "Now run: make compilenow"
        ;;
    generate) require_conf; load; resolve; generate ;;
    *) echo "usage: $0 menu|old|generate" >&2; exit 2 ;;
esac
