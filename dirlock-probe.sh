#!/usr/bin/env bash
# Copyright 2026 Wine contributors
#
# This library is free software; you can redistribute it and/or
# modify it under the terms of the GNU Lesser General Public
# License as published by the Free Software Foundation; either
# version 2.1 of the License, or (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public
# License along with this library; if not, write to the Free Software
# Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA

set -eu
export LC_ALL=C.UTF-8
date
cd /root/dirlock
script=$(realpath "$0")
run=/root/dirlock/copilot-dir-mutex
build=/root/dirlock/tree/build/wow64
phase=${2:-before}
case ${1:-outer} in
cost)
    command -v strace
    command -v taskset
    exec python3 "$(dirname "$script")/tools/dirlock-cost.py" "$script" "$phase"
    ;;
save-before)
    mkdir "$run/original"
    cp -p "$build/dlls/ntdll/ntdll.so" "$run/original/ntdll.so"
    ;;
fixtures)
    src=$(dirname "$script")/tools
    mkdir -p "$run"
    flock -s /mnt/wsl/wex-timing.lock bash -ec '
        date
        gcc -shared -fPIC -Wall -Wextra -o "$1/dirlock-preload.so" "$2/dirlock-preload.c" -ldl
        gcc -Wall -Wextra -o "$1/dirlock-noxattrat" "$2/dirlock-noxattrat.c"
        for cpu in x86_64 i686; do
            "$cpu-w64-mingw32-gcc" -Wall -O2 -o "$1/dirlock-$cpu.exe" "$2/dirlock-test.c"
            "$cpu-w64-mingw32-gcc" -Wall -O2 -o "$1/iosb-probe-$cpu.exe" "$2/dirlock-iosb-probe.c"
        done
    ' bash "$run" "$src"
    ;;
build)
    src=$(dirname "$script")
    flock -s /mnt/wsl/wex-timing.lock bash -ec '
        date
        # Sync only the three files the Unix ntdll target needs. The supplied
        # full-tree Git scan can stall on the Windows-mounted filesystem.
        for name in file.c server.c unix_private.h; do
            tr -d "\r" <"$1/dlls/ntdll/unix/$name" >"$2/$name"
            test -s "$2/$name"
        done
        for name in file.c server.c unix_private.h; do
            cp "$2/$name" "/root/dirlock/tree/wine/dlls/ntdll/unix/$name"
        done
        # Reuse the already-assembled rules; this patch changes no build metadata.
        nice -n 19 make -C /root/dirlock/tree/build/wow64 -o Makefile -j4 dlls/ntdll/ntdll.so
    ' bash "$src" "$run"
    ;;
tsan-build)
    mkdir "$run/tsan"
    flock -s /mnt/wsl/wex-timing.lock bash -ec '
        date
        cd /root/dirlock/tree/build/wow64
        make -n -o Makefile -W ../../wine/dlls/ntdll/unix/file.c -W ../../wine/dlls/ntdll/unix/server.c \
            dlls/ntdll/ntdll.so >"$1/tsan/commands"
        while IFS= read -r line; do
            while [[ $line == *\\ ]]; do
                IFS= read -r rest
                line="${line%\\}$rest"
            done
            read -r -a cmd <<<"$line"
            if [[ $line == *" -c -o dlls/ntdll/unix/file.o "* || $line == *" -c -o dlls/ntdll/unix/server.o "* ||
                  $line == *" -o dlls/ntdll/ntdll.so "* ]]; then
                for i in "${!cmd[@]}"; do
                    case ${cmd[i]} in
                        dlls/ntdll/unix/file.o) cmd[i]="$1/tsan/file.o" ;;
                        dlls/ntdll/unix/server.o) cmd[i]="$1/tsan/server.o" ;;
                        dlls/ntdll/ntdll.so) cmd[i]="$1/tsan/ntdll.so" ;;
                    esac
                done
                "${cmd[@]}" -fsanitize=thread
            fi
        done <"$1/tsan/commands"
        test -s "$1/tsan/ntdll.so"
    ' bash "$run"
    ;;
casefold-image)
    mkdir -p "$run"
    test ! -e "$run/casefold.img"
    truncate -s 64M "$run/casefold.img"
    mkfs.ext4 -q -O casefold -E encoding=utf8 "$run/casefold.img"
    ;;
summary)
    for log in "$run/$phase/"*-ntdll-*.log "$run/$phase/"*-kernel*-file.log "$run/$phase/"*-shell32-*.log; do
        printf '\n%s\n' "${log##*/}"
        grep -E 'Test failed|Tests skipped|: Skipping|[[:digit:]] tests executed' "$log" || true
    done
    ;;
capabilities)
    uname -r
    command -v valgrind clang mkfs.vfat mkfs.ext4 chattr losetup || true
    ls -l /dev/loop-control 2>/dev/null || true
    printf '#include <sys/syscall.h>\n' | gcc -dM -E - | grep getxattrat || true
    gcc -print-file-name=libtsan.so
    ;;
recipes)
    cd "$build"
    grep -A 5 -E '^dlls/ntdll/(unix/(file|server)\.o|ntdll\.so):' Makefile
    ;;
outer)
    mkdir -p "$run"
    mkdir "$run/$phase"
    chown 65534:65534 "$run/$phase"
    exec unshare -nm --propagation private bash "$script" namespace "$phase"
    ;;
namespace)
    # Keep host /root permissions unchanged; expose only this task's tree to the test user.
    exec 9< /root/dirlock
    mount -t tmpfs -o mode=0755 tmpfs /root
    mkdir /root/dirlock
    mount --no-canonicalize --bind /proc/self/fd/9 /root/dirlock
    exec 9<&-
    mount -t tmpfs -o mode=1777 tmpfs /tmp
    mkdir -m 1777 /tmp/.X11-unix
    if [[ $phase == casefold-* ]]; then
        mkdir "$run/$phase/casefold"
        mount -o loop "$run/casefold.img" "$run/$phase/casefold"
        mkdir "$run/$phase/casefold/names"
        chattr +F "$run/$phase/casefold/names"
        chown 65534:65534 "$run/$phase/casefold/names"
    fi
    if [[ $phase == tsan-run ]]; then
        mount --bind "$run/tsan/ntdll.so" "$build/dlls/ntdll/ntdll.so"
    fi
    if [[ $phase == *-original ]]; then
        mount --bind "$run/original/ntdll.so" "$build/dlls/ntdll/ntdll.so"
    fi
    if [[ $phase == ship-* ]]; then
        # Rows that must list the same with the original and the new ntdll.so.
        for cpu in x86_64 i686; do
            for t in attrs nodump; do
                r=$run/$phase/$cpu-$t/rows
                mkdir -p "$r/sub" "$r/mnt" "$r/noexec" "$run/$phase/$cpu-$t/work"
                : >"$r/sub/target.txt"
                : >"$r/noexec/inside.txt"
                ln -s sub "$r/linkdir"
                ln -s sub/target.txt "$r/linkfile"
                ln -s missing "$r/dangling"
                ln -s loop "$r/loop"
                : >"$r/$(printf 'n%.0s' {1..251}).txt"
                mount -t tmpfs -o mode=0777 tmpfs "$r/mnt"
                chown -R 65534:65534 "$run/$phase/$cpu-$t"
                chmod 0644 "$r/noexec"
            done
        done
    fi
    cd "$run/$phase"
    # Phases named *noxat* run with getxattrat refused (ENOSYS), as on kernels before 6.13.
    noxat=()
    if [[ $phase == *noxat* ]]; then noxat=("$run/dirlock-noxattrat"); fi
    exec "${noxat[@]}" setpriv --reuid 65534 --regid 65534 --clear-groups env \
        HOME="$PWD" USER=nobody LOGNAME=nobody WINEPREFIX="$PWD/prefix" \
        WINESERVER="$build/server/wineserver" WINEDLLOVERRIDES=mscoree,mshtml= \
        WINEDEBUG=-all xvfb-run -a -e "$PWD/xvfb.log" bash "$script" tests "$phase"
    ;;
tests)
    cd "$run/$phase"
    if [[ $phase == cost-* ]]; then
        timeout --foreground --signal=TERM 90 "$build/wine" wineboot -u >boot.log 2>&1
        "$build/server/wineserver" -w
        exec taskset -c "$DIRLOCK_CPU" python3 "$(dirname "$script")/tools/dirlock-cost.py" worker "$run" "$build"
    fi
    id
    if [[ $phase == tsan-run ]]; then
        date
        status=0
        timeout --foreground --signal=TERM 90 \
            env LD_PRELOAD="$(gcc -print-file-name=libtsan.so)" TSAN_OPTIONS=halt_on_error=1 \
            "$build/wine" "$run/dirlock-x86_64.exe" stress >tsan.log 2>&1 || status=$?
        printf 'TSan Wine stress exit=%s\n' "$status"
        cat tsan.log
        exit "$status"
    fi
    timeout --foreground --signal=TERM 90 "$build/wine" wineboot -u >boot.log 2>&1
    "$build/server/wineserver" -w
    if [[ $phase == casefold-* ]]; then
        for cpu in x86_64 i686; do
            date
            status=0
            timeout --foreground --signal=TERM 45 "$build/wine" "$run/dirlock-$cpu.exe" casefold \
                >"$cpu-casefold.log" 2>&1 || status=$?
            printf '%s casefold exit=%s\n' "$cpu" "$status"
            cat "$cpu-casefold.log"
        done
        "$build/server/wineserver" -w
        exit
    fi
    if [[ $phase != custom-* && $phase != bench-* && $phase != ship-* && $phase != contend-* && $phase != kill-* && $phase != cwd-* ]]; then
        for arch in x86_64-windows i386-windows; do
            for suite in ntdll:directory ntdll:file kernel32:file kernelbase:file shell32:shlfileop; do
                date
                dll=${suite%:*}
                test=${suite#*:}
                log=$arch-$dll-$test.log
                status=0
                timeout --foreground --signal=TERM 180 "$build/wine" "$build/dlls/$dll/tests/$arch/${dll}_test.exe" \
                    "$test" >"$log" 2>&1 || status=$?
                printf '%s %s exit=%s\n' "$arch" "$suite" "$status"
                tail -4 "$log"
            done
        done
    fi
    if [[ $phase != suites-* ]]; then
        for cpu in x86_64 i686; do
            scenarios=(blocked recycle stress bench)
            if [[ $phase == *-after ]]; then scenarios+=(terminate fault); fi
            if [[ $phase == bench-* ]]; then scenarios=(bench); fi
            if [[ $phase == verify-* ]]; then scenarios=(blocked recycle stress terminate fault slow killcalls cwd); fi
            if [[ $phase == cwd-* ]]; then scenarios=(cwd); fi
            if [[ $phase == ship-* ]]; then scenarios=(attrs nodump); fi
            if [[ $phase == contend-* ]]; then scenarios=(contend); fi
            if [[ $phase == kill-* ]]; then scenarios=(killcalls); fi
            for test in "${scenarios[@]}"; do
                date
                mkdir -p "$cpu-$test"
                (
                    cd "$cpu-$test"
                    if [[ -d work ]]; then cd work; fi
                    status=0
                    if [[ $test == bench || $test == contend ]]; then
                        mkdir listing lookup small
                        for ((i = 9999; i >= 0; i--)); do
                            printf -v name 'File%05d.dat' "$i"
                            : >"listing/$name"
                            if ((i < 32)); then : >"lookup/$name"; fi
                            if ((i < 20)); then : >"small/$name"; fi
                        done
                    fi
                    date
                    case $test in
                    blocked|recycle|terminate)
                        timeout --foreground --signal=TERM 45 env LD_PRELOAD="$run/dirlock-preload.so" \
                            DIRLOCK_ENTERED="$PWD/entered" DIRLOCK_RELEASE="$PWD/release" \
                            "$build/wine" "$run/dirlock-$cpu.exe" "$test" >result.log 2>&1 || status=$? ;;
                    slow)
                        timeout --foreground --signal=TERM 120 env LD_PRELOAD="$run/dirlock-preload.so" DIRLOCK_SLOW=1 \
                            "$build/wine" "$run/dirlock-$cpu.exe" slow >result.log 2>&1 || status=$? ;;
                    cwd)
                        timeout --foreground --signal=TERM 120 env LD_PRELOAD="$run/dirlock-preload.so" DIRLOCK_SLOW=1 \
                            "$build/wine" "$run/dirlock-$cpu.exe" cwd >result.log 2>&1 &
                        for ((i = 0; i < 600; i++)); do [[ ! -e check ]] || break; sleep 0.1; done
                        kept=0; threads=0
                        for pid in $(pgrep -f "^$run/dirlock-$cpu.exe cwd"); do
                            for t in /proc/$pid/task/*; do
                                threads=$((threads + 1))
                                case $(readlink "$t/cwd") in */slow) kept=$((kept + 1)) ;; esac
                            done
                        done
                        : >checked
                        wait $! || status=$?
                        if ((threads < 2)); then status=99; fi
                        if ((kept)); then status=1; fi
                        printf '%s threads, %s of them still in the folder of a finished listing\n' "$threads" "$kept" >>result.log ;;
                    nodump)
                        "$build/server/wineserver" -w
                        timeout --foreground --signal=TERM 120 env LD_PRELOAD="$run/dirlock-preload.so" DIRLOCK_NODUMP=1 \
                            "$build/wine" "$run/dirlock-$cpu.exe" attrs >result.log 2>stderr.log || status=$?
                        sort -u stderr.log | grep -v '^dirlock: pid' || true
                        grep -c 'dumpable=0' stderr.log || true
                        "$build/server/wineserver" -k || true ;;
                    *)
                        timeout --foreground --signal=TERM 300 "$build/wine" "$run/dirlock-$cpu.exe" "$test" \
                            >result.log 2>&1 || status=$? ;;
                    esac
                    printf '%s %s exit=%s\n' "$cpu" "$test" "$status"
                    cat result.log
                )
            done
        done
    fi
    "$build/server/wineserver" -w
    ;;
*)
    printf 'Unknown mode: %s\n' "$1" >&2
    exit 2 ;;
esac
