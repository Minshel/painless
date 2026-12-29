#!/bin/sh
# Generated from sysreport.ps by psl -sh

app_name="painless-sysreport"
readonly app_name

version="1.0"
readonly version

max_checks=4
readonly max_checks

export REPORT_USER=""${USER}""

divider() {
    for _psl_i in $(seq 1 44); do
        printf "-"
    done
    printf "\n"
}

kv() {
    printf "  "$label": {1}\n"
}

header() {
    divider
    printf $(printf "  %s v%s\n" $app_name $version)
    divider
}

collect_system_info() {
    host=$(hostname)
    kernel=$(uname -sr)
    arch=$(uname -m)
    cwd=$(pwd)
    user=${REPORT_USER}
    printf "[System]\n"
    kv "Host" $host
    kv "User" $user
    kv "Kernel" $kernel
    kv "Arch" $arch
    kv "Directory" $cwd
}

check_tools() {
    printf "\n[Toolchain Check]\n"
    passed=0
    i=0
    while [ $i -lt $max_checks ]; do
        tool="sh"
        if [ $i -eq 0 ]; then
            tool="clang"
        else
            if [ $i -eq 1 ]; then
                tool="bmake"
            else
                if [ $i -eq 2 ]; then
                    tool="git"
                else
                    tool="uname"
                fi
            fi
        fi
        rc=$(exec "which "$tool" >/dev/null 2>/dev/null")
        if [ $rc -eq 0 ]; then
            passed=$(( passed + 1 ))
            printf $(printf "  [OK]   %s\n" $tool)
        else
            printf $(printf "  [MISS] %s\n" $tool)
        fi
        i=$(( i + 1 ))
    done
    return $passed
}

count_entries() {
    printf "\n[Workspace Entries]\n"
    n=0
    total_str=$(ls -1 | wc -l)
    while :; do
        n=$(( n + 1 ))
        if [ $n -eq 1 ]; then
            printf $(printf "  Files/dirs in cwd: %s\n" $total_str)
            break
        fi
    done
}

# disabled function legacy_banner()

report() {
    ./psl examples/sysreport.ps
}
alias report='report'

header

collect_system_info

ok_count=$(check_tools)
readonly ok_count

count_entries

printf "\n"

divider

if [ $ok_count -eq $max_checks ]; then
    printf $(printf "Result: %d/%d checks passed!\n" $ok_count $max_checks)
else
    printf "Result: "$ok_count"/"$max_checks" checks passed.\n"
fi

divider
