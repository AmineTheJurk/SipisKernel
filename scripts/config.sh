#!/usr/bin/env bash
# SipisKernel configuration tool: menu | old | generate
set -eu
cd "$(dirname "$0")/.."

CONF=.configcompile
NAMES=(); DEPS=(); DESCS=(); MENUS=()
declare -A VAL

while IFS='|' read -r name def dep desc sub; do
    [[ -z $name || $name == \#* ]] && continue
    NAMES+=("$name"); DEPS+=("$dep"); DESCS+=("$desc"); MENUS+=("$sub")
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

# Does this option open a submenu?
has_submenu() {
    local m
    for m in "${MENUS[@]}"; do [[ $m == "$1" ]] && return 0; done
    return 1
}

menu() {
    if [[ ! -t 0 ]]; then echo "newconfig needs an interactive terminal." >&2; exit 1; fi
    load; resolve
    local page="" title="" cur=0 back=0 msg="" dirty=0 key rest i n mark ptr extra count idx
    local -a items
    local top=0 view lines last
    while true; do
        items=()
        for i in "${!NAMES[@]}"; do [[ ${MENUS[$i]} == "$page" ]] && items+=("$i"); done
        count=${#items[@]}
        idx=${items[$cur]}

        printf '\033[H\033[2J'
        if [[ -z $page ]]; then
            echo "=== SipisKernel configuration (x86 32-bit) ==="
            echo "Up/Down (J/K): move   Y: enable   N: disable   Enter: open submenu"
            echo "S: save   E: exit"
        else
            echo "=== $title ==="
            echo "Up/Down (J/K): move   Y: enable   N: disable   B: back"
            echo "S: save   E: exit"
        fi
        echo
        # Long pages scroll so the header stays on screen.
        lines=$(stty size 2>/dev/null | cut -d' ' -f1) || lines=""
        [[ $lines =~ ^[0-9]+$ && $lines -gt 0 ]] || lines=24
        view=$(( lines - 9 )); (( view < 5 )) && view=5
        (( cur < top )) && top=$cur
        (( cur >= top + view )) && top=$(( cur - view + 1 ))
        (( top + view > count )) && top=$(( count - view ))
        (( top < 0 )) && top=0
        last=$(( top + view )); (( last > count )) && last=$count
        if (( top > 0 )); then echo "     (more above)"; fi
        for (( n = top; n < last; n++ )); do
            i=${items[$n]}
            mark=' '; [[ ${VAL[${NAMES[$i]}]} == y ]] && mark='*'
            ptr=' ';  [[ $n -eq $cur ]] && ptr='>'
            extra=""
            if has_submenu "${NAMES[$i]}"; then extra="  --->"; fi
            printf ' %s [%s] %s%s\n' "$ptr" "$mark" "${DESCS[$i]}" "$extra"
        done
        if (( last < count )); then echo "     (more below)"; fi
        echo
        if [[ -z $page ]]; then
            echo "Always built: console, interrupts, timer, keyboard, ELF loader"
        fi
        echo "$msg"
        IFS= read -rsn1 key || break
        msg=""
        if [[ $key == $'\033' ]]; then
            rest=""; read -rsn2 -t 1 rest || true
            case $rest in
                '[A'|'OA') key=k ;;
                '[B'|'OB') key=j ;;
                '[C'|'OC') key="" ;;
                '[D'|'OD') key=b ;;
                *) continue ;;
            esac
        fi
        case $key in
            k|K) cur=$(( (cur + count - 1) % count )) ;;
            j|J) cur=$(( (cur + 1) % count )) ;;
            y|Y) enable "$idx"; dirty=1; cur=$(( (cur + 1) % count )) ;;
            n|N) VAL[${NAMES[$idx]}]=n; resolve; dirty=1; cur=$(( (cur + 1) % count )) ;;
            "")  if has_submenu "${NAMES[$idx]}"; then page=${NAMES[$idx]}; title=${DESCS[$idx]}; back=$cur; cur=0; fi ;;
            b|B) if [[ -n $page ]]; then page=""; cur=$back; fi ;;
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
