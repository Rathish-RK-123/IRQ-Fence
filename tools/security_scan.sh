#!/bin/sh
# security_scan.sh - repeatable secret / privacy scan of this repository.
#   sh tools/security_scan.sh            tracked files of the working tree
#   sh tools/security_scan.sh --history  every commit reachable from any ref
# Needs git (ERE patterns only). Prints counts and the locations of findings,
# never the matched secret itself for the HIGH classes. Exit status 1 if any
# HIGH finding exists, else 0. INFO classes are reported for review only.
MODE=${1:-tree}
H=0
scan() {  # scan SEVERITY NAME ERE [allow-ERE]
    if [ "$MODE" = --history ]; then
        hits=$(git log --all -p --no-color | grep -E -- "$3" | { [ -n "$4" ] && grep -v -E -- "$4" || cat; } | wc -l | tr -d ' ')
        where=""
    else
        list=$(git grep -I -n -E -- "$3" -- . ':!tools/security_scan.sh' | { [ -n "$4" ] && grep -v -E -- "$4" || cat; })
        hits=$(printf '%s' "$list" | grep -c . )
        where=$(printf '%s\n' "$list" | cut -d: -f1,2 | head -8 | tr '\n' ' ')
    fi
    printf '%-5s %-22s %5s  %s\n' "$1" "$2" "$hits" "$where"
    [ "$1" = HIGH ] && [ "$hits" != 0 ] && H=1
    return 0
}
echo "security scan ($MODE) of $(git rev-parse --short HEAD 2>/dev/null) - $(git ls-files | wc -l | tr -d ' ') tracked files"
scan HIGH private-key-block   'BEGIN [A-Z ]*PRIVATE KEY'
scan HIGH github-token        'gh[pousr]_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,}'
scan HIGH aws-access-key      'AKIA[0-9A-Z]{16}'
scan HIGH slack-or-bearer     'xox[abpr]-[A-Za-z0-9-]{10,}|[Bb]earer [A-Za-z0-9._-]{20,}'
scan HIGH password-assignment '([Pp]assword|PASSWORD|passwd)[ ]*[:=][ ]*[^ <`$*.]{4,}'
scan HIGH email-address       '[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+\.[A-Za-z]{2,}' 'users\.noreply\.github\.com|@<|example\.(com|org)'
scan HIGH private-ipv4        '(^|[^0-9.])(192\.168|10\.[0-9]{1,3}|172\.(1[6-9]|2[0-9]|3[01]))\.[0-9]{1,3}\.[0-9]{1,3}([^0-9]|$)'
scan HIGH windows-user-path   '[Cc]:\\+[Uu]sers\\+[A-Za-z0-9]'
scan HIGH ssh-host-fingerprint 'SHA256:[A-Za-z0-9+/]{43}'
scan INFO ssh-key-filename    'irqfence_qnx|id_rsa|id_ed25519'
scan INFO default-qnx-user    'qnxuser'
scan INFO default-hostname    'qnxpi'
if [ "$MODE" != --history ]; then
    b=$(git ls-files | grep -E '\.(o|a|so|so\.[0-9]+|exe|bin|kev|zip|tar|gz|key|p12|pfx)$' | wc -l | tr -d ' ')
    printf '%-5s %-22s %5s\n' HIGH tracked-binaries "$b"
    [ "$b" != 0 ] && H=1
fi
[ $H = 0 ] && echo "security scan: no HIGH finding" || echo "security scan: HIGH FINDINGS - review before publishing"
exit $H
