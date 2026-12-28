#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs snippets through vsh and through bash and compares output and exit status.

usage: tests/shell.py [path-to-vsh] [-v]
"""

import concurrent.futures as cf, os, re, subprocess, sys, tempfile, pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
args = [a for a in sys.argv[1:] if not a.startswith("-")]
VSH = (
    os.path.abspath(args[0]) if args else str(ROOT / "build/user/vsh")
)  # the one that is shipped; it runs on Linux as well
CASES = r"""
echo hello world
echo "a  b" c   d
echo 'single $HOME' "double $((1+2))" \$x \\ "\$y" '\n'
x=5; echo $x ${x} "$x" '$x' ${x}y
x="a b  c"; echo $x; echo "$x"; set -- $x; echo $#
set -- a "b c" d; echo $#; for i in "$@"; do echo "[$i]"; done; for i in $@; do echo "<$i>"; done; for i in "$*"; do echo "{$i}"; done
set --; echo $#; for i in "$@"; do echo no; done; echo "[$*]"
set -- "" a ""; echo $#; for i in "$@"; do echo "[$i]"; done; for i in $@; do echo "<$i>"; done
IFS=:; x=a:b::c; set -- $x; echo $#; for i in $x; do echo "[$i]"; done
IFS=,; set -- 1 2 3; echo "$*"; echo $*
IFS=; x="a b"; set -- $x; echo $#
x=" a b "; for i in $x; do echo "[$i]"; done; for i in x$x; do echo "[$i]"; done
IFS=' ,'; x='a , b,,c , '; for i in $x; do echo "[$i]"; done
echo ${undefined:-default} ${undefined-def} ${undefined:+set} ${undefined+set}
x=; echo "${x:-default}" "${x-def}" "${x:+set}" "${x+set}"
x=1; echo "${x:-default}" "${x-def}" "${x:+set}" "${x+set}"
echo ${y:=assigned}; echo $y
(echo ${zz:?must be set}) 2>/dev/null; echo $?
x=/usr/local/lib/libfoo.so.1; echo ${x##*/} ${x#*/} ${x%/*} ${x%%.*} ${x%.*}
x=aaabbb; echo ${#x} ${x#a} ${x##a} ${x#a*} ${x##a*} ${x%b*} ${x%%b*}
x='a*b'; echo "${x#a\*}" "${x#'a*'}" "${x%\*b}"
x=hello; echo ${x/l/L} ${x//l/L} ${x/#h/J} ${x/%o/0} ${x/xyz/q} ${x//l/}
x=hello; echo ${x:1} ${x:1:3} ${x: -3} ${x:0:-1} ${x^} ${x^^}
x='a b'; echo ${x// /_}; p='a/b/c'; echo ${p//\//-}
echo "${x:-"quoted inside"}" ${x:-"a  b"} ${x:-a  b}
x="${undefined:-a b}"; echo "$x"; for i in ${undefined:-a b}; do echo "[$i]"; done; for i in ${undefined:-"a b"}; do echo "[$i]"; done
echo $(echo sub) `echo back` "$(echo "nested $(echo deep)")"
echo "$(printf 'a\nb\n\n\n')" end
x=$(echo 'a  b'); echo $x; echo "$x"
echo `echo \`echo inner\`` "`echo \"q\"`"
x=$(false); echo $?; x=$(exit 3); echo $?; y=1 x=$(exit 4); echo $? $y
false; r=$?; echo "$r" $?; sh -c "exit 3"; r=$?; echo $r; (exit 4); r=$? q=$?; echo $r $q $?
f() { return 5; }; f; r=$?; echo $r; false || r=$?; echo $r; r=$(exit 7); q=$?; echo $q; false; x=$(echo $?); echo $x $?
false; e=; $e; echo $?; false; >f1; echo $?; $(exit 6); echo $?
false; x=${none:-$?}; echo $x; false; x=$(($?+1)); echo $x; false; r=$? t=$?; echo $r $t; if false; then :; else r=$?; echo $r; fi
trap 'r=$?; echo bye $r' EXIT; (exit 9); echo $?; exit 8
set -e; r=0; false || r=$?; echo $r; r=$(false) || r=x$?; echo $r; r=$(exit 3); echo never
echo $((1+2*3)) $(((1+2)*3)) $((10/3)) $((10%3)) $((-7/2)) $((1<<4)) $((255>>2)) $((5&3)) $((5|3)) $((5^3)) $((~5)) $((!5)) $((!0))
echo $((1<2)) $((2<=2)) $((3>4)) $((3>=4)) $((1==1)) $((1!=1)) $((1&&0)) $((1||0)) $((1?2:3)) $((0?2:3)) $((2**10))
x=5; echo $((x+1)) $(($x+1)) $((x+=3)) $x $((x++)) $x $((++x)) $x $((x--)) $((--x)) $((x=9)) $x
echo $((0x1f)) $((010)) $((1,2)) $((2-1-1)) $((100/10/2)) $((1 ? 0 ? 1 : 2 : 3))
i=0; while [ $i -lt 5 ]; do i=$((i+1)); [ $i = 2 ] && continue; [ $i = 4 ] && break; echo $i; done
until false; do echo once; break; done; for i in 1 2 3; do for j in a b; do [ $i$j = 2a ] && continue 2; [ $i = 3 ] && break 2; echo $i$j; done; done
if true; then echo yes; else echo no; fi; if false; then echo yes; elif true; then echo elif; else echo no; fi; if false; then :; fi; echo $?
case abc in a) echo 1;; a*) echo 2;; *) echo 3;; esac; case x in (x|y) echo xy;; esac; case "a*" in "a*") echo lit;; esac; case q in a) ;; esac; echo $?
case foo in f?o) echo q;; esac; case 5 in [0-9]) echo digit;; esac; case z in [!a-y]) echo not;; esac; x='*'; case abc in "$x") echo bad;; $x) echo glob;; esac
f() { echo "f $1 $#"; return 3; }; f a b; echo $?; f; g() ( x=9; echo in $x ); x=1; g; echo $x
f() { local v=2; x=3; echo $v; }; v=1; x=1; f; echo $v $x
f() { [ $1 -le 1 ] && { echo 1; return; }; echo $(( $1 * $(f $(($1-1))) )); }; f 6
true && echo a || echo b; false && echo a || echo b; ! true; echo $?; ! false && echo c
(exit 5); echo $?; (x=2; echo $x); echo ${x:-unset}; { echo grp; echo two; } | cat; { echo x; } > /dev/null
echo a | cat | tr a b; echo one two | while read a b; do echo "$b $a"; done; printf 'x y z\n' | { read a b; echo "[$a][$b]"; }
false | true; echo $?; true | false; echo $?; exit 3 | exit 4; echo $?
echo out; echo err >&2; { echo o; echo e >&2; } 2>&1 | sort; ls /nonexistent 2>/dev/null; echo $(( $? != 0 ))
echo abc > f1; cat < f1; echo def >> f1; cat f1; cat <f1 >f2; wc -l < f2 | tr -d ' '; echo x >| f1; cat f1
cat <<E; echo after
line $((1+1)) $HOME_NOT
  "quotes" \$x \\
E
cat <<'E'; echo after
line $((1+1)) \$x
E
cat <<-E
	tab removed
		two
	E
cat <<A; cat <<B
first
A
second
B
x=$(cat <<E
in subst
E
); echo "$x"
while read l; do echo "[$l]"; done <<E
a b
  c\
d
E
cat <<< "here string $((3*3))"
exec 3>f3; echo to3 >&3; exec 3>&-; cat f3; exec 4<f3; read a <&4; echo $a
echo a b c | (read x y; echo $y; echo $x); printf '%s\n' a 'b c'; printf '%d %5d|%-5s|%05.1f %x %o %c%%\n' 5 6 ab 3.14159 255 8 zeta
printf '%s-%s\n' 1 2 3; printf 'a\tb\\n\n'; printf '%b' 'x\ty\n'; printf '\101\x42\n'; printf '%s\n'; printf 'no args\n'
echo -n abc; echo; echo -e 'a\tb\nc'; echo -E 'a\tb'; echo - -- -x; echo ''
touch aa ab bc .hid; echo a*; echo ?c; echo [ab]b; echo *; echo .h*; echo "a*" 'a*' a\*; echo nomatch*; mkdir d; touch d/x d/y; echo d/*; echo */x
x='a*'; echo $x; echo "$x"; set -f; echo a*; set +f
echo {a,b,c} x{1,2}y {1..5} {c..a} {a,b}{1,2} "{a,b}" {a} {} a{b,c{d,e}}f {3..1}
echo ~ | sed "s:$HOME:H:"; echo ~/x | sed "s:$HOME:H:"; echo "~" \~ a~; x=~/y; echo $x | sed "s:$HOME:H:"
test 1 -eq 1 && echo t; [ a = a ] && echo t; [ a != a ] || echo f; [ -z "" ] && echo z; [ -n "x" ] && echo n; [ -f /etc/passwd ] && echo file; [ -d /etc ] && echo dir; [ ! -e /nope ] && echo ne
[ 1 -lt 2 -a 3 -gt 2 ] && echo and; [ 1 -gt 2 -o 3 -gt 2 ] && echo or; [ "" ]; echo $?; [ x ]; echo $?; [ "(" = "(" ]; echo $?; [ ! x ]; echo $?; [ -f ]; echo $?
[ abc -eq 1 ] 2>/dev/null; echo $?; [[ abc == a* ]] && echo dbl; [[ -n x && 1 -lt 2 ]] && echo both; [[ a == b || c == c ]] && echo either
eval 'x=3; echo $x'; eval echo '$x' "\$x"; y='echo hi'; $y; eval "$y there"; x='a b'; eval "z=\"$x\""; echo $z
x=1; unset x; echo ${x-gone}; readonly r=5; echo $r; (r=6) 2>/dev/null; echo $?; export E=v; sh -c 'echo $E'; F=w sh -c 'echo $F'; echo ${F-unset}
x=1 y=2; echo $x$y; x=3 true; echo $x; f() { echo $q; }; q=5 f; echo ${q-unset}
set -e; false || true; if false; then :; fi; ! true; echo still; (false; echo no) || echo sub; false; echo never
set -u; (echo $nope) 2>/dev/null; echo $?; echo ${nope-ok}
trap 'echo bye' EXIT; echo hi
trap 'echo got' USR1; kill -USR1 $$; echo after; trap - USR1; trap 'echo t1' TERM; kill $$; echo alive
(trap 'echo subbye' EXIT; echo in); echo out; trap '' INT; kill -INT $$; echo survived
sleep 0.05 & wait $!; echo $?; (exit 7) & wait $!; echo $?; false & wait; echo $?; { sleep 0.01; echo bg; } & wait
while getopts ab:c o -a -b val -c rest; do echo "$o ${OPTARG-}"; done; echo $OPTIND
set -- -x -yfoo arg; while getopts xy: o; do case $o in x) echo X;; y) echo "Y=$OPTARG";; esac; done; shift $((OPTIND-1)); echo $1
set -- 1 2 3 4; shift; echo $1 $#; shift 2; echo $1 $#; shift 5 2>/dev/null; echo $#
echo 'a:b c:d' | while IFS=: read x y z; do echo "$x|$y|$z"; done; echo '  lead trail  ' | { read x; echo "[$x]"; }; echo 'a\tb' | { read x; echo "$x"; }; echo 'a\tb' | { read -r x; echo "$x"; }
printf 'nonewline' | { read x; echo $? $x; }; printf '' | { read x; echo $?; }; echo 'a,b,,c' | { IFS=, read a b c d; echo "$a|$b|$c|$d"; }
command -v cd; command echo hi; command -v nosuchthing_x; echo $?; type nosuchthing_x 2>/dev/null; echo $?
nosuchcommand_x 2>/dev/null; echo $?; /etc/passwd 2>/dev/null; echo $?; /nonexistent/x 2>/dev/null; echo $?
printf 'echo script $1 $#; exit 4\n' > s.sh; sh s.sh a b; echo $?; chmod +x s.sh; ./s.sh q; echo $?; . ./s.sh
printf 'v=from_source; return 6; echo no\n' > t.sh; . ./t.sh; echo $? $v
alias_test=1; echo $'tab\there' $'q\'q' $'\x41\101\e[0m' | cat -v
echo a;echo b;;
echo "unterminated
if true; then echo x
for i in 1 2 3
do
  echo $i   # comment
done # another
# whole line comment
echo a#b "#c" '#d' \#e
f() {
  if [ "$1" = x ]; then
    echo isx
  else
    echo notx
  fi
}
f x; f y
echo one \
two
cat <<E | tr a-z A-Z | sed 's/B/_/'
abc
E
x="line1
line2"; echo "$x"; echo $x
y=$(for i in 1 2 3; do echo -n $i; done); echo $y; case $y in 123) echo ok; esac
[ -t 0 ]; echo $?; echo ${#}; echo ${##}; x=abc; echo ${#x}; echo "${x}"'${x}'
z=5; ( z=6; ( z=7; echo $z ); echo $z ); echo $z; echo $(z=8; echo $z) $z
a=1; b=2; a=$b b=$a; echo $a $b; a=x; a+=y; echo $a
echo $((  3 +
 4 )); echo $( echo multi
echo line )
if [ 1 ]; then echo a; fi; if ! false; then echo b; fi; while false; do :; done; echo $?; for i in; do echo x; done; echo $?
true; echo "$?"; f() { return; }; false; f; echo $?; f() { false; }; f; echo $?; f() { :; }; false; f; echo $?
x='$(echo no)'; echo $x "$x"; x='`echo no`'; echo "$x"; echo "\`"; echo "a\b" 'a\b' a\b
for f in a b; do case $f in a) continue;; esac; echo $f; done; i=0; while :; do i=$((i+1)); case $i in 3) break;; esac; done; echo $i
{ echo a; echo b; } > o1; cat o1; if true; then echo in; fi > o2; cat o2; for i in 1 2; do echo $i; done >> o2; cat o2; while read x; do echo "r$x"; done < o2
echo "$(echo 'a)b')" $(echo ")") "$(case x in x) echo paren;; esac)"
echo "a$(echo b)c$((1+1))d${undefined:-e}f"; echo ${undefined:-$(echo x)}${undefined:-`echo y`}; echo "${undefined:-"$(echo "z z")"}"
pwd | grep -c /; cd /; pwd; cd - >/dev/null; [ "$PWD" = "$(pwd)" ] && echo same; (cd /etc; pwd); cd /nonexistent 2>/dev/null; echo $?
umask 022; umask; umask 077; umask; ulimit -n >/dev/null; echo $?
x=aXbXc; IFS=X; echo $x; echo "$x"; set -- $x; echo $3; unset IFS; echo $x
echo "${x#*[0-9]}" ; v=foo123bar; echo ${v%%[0-9]*} ${v##*[0-9]} ${v//[0-9]/} ${v//[a-z]/.}
set -- a b c; echo ${1} ${2}x $3 ${4-none} ${@} "${@}" "$#"; echo "${@#a}"; echo "x$@y"
set -- 'a b' c; for i in x"$@"y; do echo "[$i]"; done; for i in "$@" z; do echo "($i)"; done
seq 3 | while read n; do [ $n = 2 ] && continue; echo $n; done | tac
: ${v:=x}; : > empty; cat empty; echo $?; > empty2; [ -e empty2 ] && echo made
exec 2>/dev/null; echo vis; echo hid >&2; exec 5>&1; echo dup >&5
echo a 2>&1 >/dev/null | cat; { echo e >&2; echo o; } 2>&1 >/dev/null | cat; echo x >&2 2>/dev/null
[ "a b" = "a b" ] && echo eq; [ a -nt b ] ; echo $?; [ -s f1x ]; echo $?; test; echo $?; test ! ; echo $?
exit
false; exit
(exit 300); echo $?; exit 257
f() { exit 9; }; f; echo no
echo $0 | grep -c sh; sh -c 'echo $0 $1 $#' name arg; sh -c 'exit 6'; echo $?
echo $$ | grep -c '^[0-9]'; sh -c 'kill -9 $$' 2>/dev/null; echo $?; sh -c 'kill -TERM $$' 2>/dev/null; echo $?
x=1; while [ $x -le 3 ]; do echo $x; x=$((x+1)); done | { while read y; do s=$((s+y)); done; echo $s; }
t() { echo "$FUNC$1"; [ $1 -gt 0 ] && t $(($1-1)); return 0; }; t 3
echo ${x:+"$x"}; a='x y'; echo ${a:+"$a z"}; for i in ${a:+"$a" b}; do echo "[$i]"; done
p=/a/b/c.tar.gz; b=${p##*/}; echo $b ${b%%.*} ${b#*.} ${p%/*/*}; d=$(dirname $p); echo $d; echo $(basename $p .gz)
n=0; for f in 1 2 3; do n=$(expr $n + $f); done; echo $n; x=`expr 5 \* 6`; echo $x
sh -c 'echo "$@"' _ a b; sh -c 'echo $*' _ "a  b"; sh -euc 'x=1; echo $x; false; echo no'; echo $?
echo "a
b" | while read -r l; do printf '%s;' "$l"; done; echo; printf '%s ' "$(printf 'x\n\ny')"; echo
readonly ro=1; ro=2; echo unreachable_in_posix
unset -f f; f 2>/dev/null; echo $?; f() { echo 1; }; unset -f f; f 2>/dev/null; echo $?
echo $((08)) 2>/dev/null; echo survived
set -x; echo traced 2>/dev/null; set +x
f() { echo "${1-none}" "${2:-two}"; shift; echo $#; }; f a b c; f
if (exit 0) then echo parens; fi; if { false; } then :; else echo braces; fi
( ( echo nested ) ); ((1)) 2>/dev/null; echo done
while true; do echo inf; exit 5; done
a=(1) 2>/dev/null || true; echo skip
echo ok &&
echo cont ||
echo no
echo a |
cat
f () { echo spaced; }
f
f() { cat; }; echo piped | f; f < f1zz 2>/dev/null; echo $?; echo in | { f; }
time_x=1; echo "$time_x$"; echo "$" $ "a$"; echo "$%"; echo a$b
x=; case $x in "") echo empty;; esac; case "" in '') echo e2;; esac; case a in ""a"") echo e3;; esac; x=abc; echo ${x%""} ${x#''}; [[ $x == "" ]] || echo ne; [[ "" == "" ]] && echo eq
eval 'f() { case $1 in "") echo none;; *) echo "some $1";; esac; }'; f; f x; g() { eval "h() { echo h$1; }"; }; g 1; h; g 2; h; f() { f() { echo second; }; echo first; }; f; f
f() { cat <<E
in $1
E
}; f a; f b; f() { local IFS=:; set -- $1; echo $2; }; f a:b:c; echo a:b:c; f() { while read x; do echo "<$x>"; done <<-X
	$1
	X
}; f q
echo "$(cat <<E
sub $(echo deep)
E
)"; case $(echo b) in a|b) echo ab;; esac; x=$(case a in a) echo $(case b in b) echo in;; esac);; esac); echo $x
[[ abc =~ ^a.c$ ]] && echo re; [[ ( a == b || 1 -eq 1 ) && ! -z x ]] && echo grouped; [[ a < b ]] && echo lt; if [[ -f /etc/passwd ]]; then echo f; fi; [[ "a b" == "a b" ]] && echo sp; x="a b"; [[ $x == a\ b ]] && echo esc
echo $"translated"; exec 3>o3; echo x >&3; echo y >&3; exec 3>&-; cat o3; { echo a >&3; } 3>o4; cat o4; exec 3<o3 4<o4; cat <&4 <&3; read a <&3; echo $a
echo \
  indented; echo "con\
tinued"; echo 'raw\
kept'
"""
# snippets where bash's own extension would differ from what POSIX and vsh do on purpose
SKIP_STATUS = ("a=(1)", "((1))", "ro=2", "$((08))", "echo a;echo b;;", "set -x")


def split(text):
    out, cur = [], []
    for line in text.strip("\n").split("\n"):  # a snippet continues while bash says that it is incomplete
        cur.append(line)
        t = "\n".join(cur) + "\n"
        r = subprocess.run(
            ["bash", "-n"], input=t, capture_output=True, text=True, env={"LANG": "C", "PATH": os.environ["PATH"]}
        )
        if "end of file" in r.stderr or "end-of-file" in r.stderr or t.rstrip("\n").endswith("\\"):
            if len(cur) < 12:
                continue
        out.append(t)
        cur = []
    if cur:
        out.append("\n".join(cur) + "\n")
    return out


def run(sh, code, tmp):
    os.makedirs(tmp)
    bind = os.path.join(tmp, "bin")
    work = os.path.join(tmp, "w")
    os.mkdir(bind)
    os.mkdir(work)
    os.symlink(sh, os.path.join(bind, "sh"))  # 'sh -c' inside a snippet uses the same shell
    env = {"PATH": bind + ":/usr/bin:/bin", "HOME": tmp, "LANG": "C", "ASAN_OPTIONS": "detect_leaks=0", "USER": "t"}
    try:
        r = subprocess.run(
            [os.path.join(bind, "sh"), "-c", code],
            cwd=work,
            env=env,
            capture_output=True,
            stdin=subprocess.DEVNULL,
            timeout=20,
        )
    except subprocess.TimeoutExpired as e:
        return b"TIMEOUT " + (e.stdout or b""), -1, b""
    return r.stdout.replace(tmp.encode(), b"T"), r.returncode, r.stderr


def one(a):
    i, code, base = a
    return (
        i,
        code,
        run("/bin/bash" if not code.startswith("[[") else "/bin/bash", code, f"{base}/b{i}"),
        run(VSH, code, f"{base}/v{i}"),
    )


bad = 0
cases = split(CASES)
with tempfile.TemporaryDirectory() as base, cf.ThreadPoolExecutor(os.cpu_count()) as ex:
    for i, code, b, v in ex.map(one, [(i, c, base) for i, c in enumerate(cases)]):
        san = b"Sanitizer" in v[2] or b"runtime error" in v[2]
        relaxed = any(s in code for s in SKIP_STATUS)
        if (b[0] != v[0] or b[1] != v[1]) and not (relaxed and v[1] >= 0) or san:
            bad += 1
            print(
                f"--- {code.rstrip()}\n  bash [{b[1]}] {b[0].decode(errors='replace')!r}\n  vsh  [{v[1]}] {v[0].decode(errors='replace')!r}\n  stderr {v[2].decode(errors='replace')[:700]!r}"
            )
print(f"{len(cases) - bad} of {len(cases)} snippets behave like bash")
sys.exit(bad != 0)
