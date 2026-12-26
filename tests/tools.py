#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares the command line tools of VectraOS (user/box) with the GNU tools of the build machine.

usage: tests/tools.py [-v] [TEXT ...]      only cases that contain one of the texts

Every case is one line of shell, run twice in a copy of the same small directory tree: once with the tools of this
machine, once with box (built with the address and undefined behaviour sanitizers). Output and exit status must agree.
The cases run inside bubblewrap: the whole disk is read-only there, /tmp is private and there is no network, so that a
mistake in rm, mv or find -delete cannot damage anything.
"""

import concurrent.futures, os, pathlib, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BOX = ROOT / "build/host/box"

CASES = r"""
# ---- cat and friends
cat a.txt b.txt
cat -n a.txt; cat -b blank.txt; cat -s blank.txt; cat -A tabs.txt; cat -E a.txt; cat -T tabs.txt; cat -v bin.dat | od -c | head
echo hi | cat - a.txt
cat missing.txt; echo $?
tac a.txt; tac noeol.txt; rev a.txt; rev utf8.txt
head -n 2 a.txt; head -2 a.txt; head -c 5 a.txt; echo; head -n -2 nums.txt; head a.txt b.txt; head -q -n1 a.txt b.txt; head -n1 -v a.txt
tail -n 2 a.txt; tail -2 a.txt; tail -c 5 a.txt; tail -n +3 nums.txt; tail -c +4 a.txt; tail a.txt b.txt; tail -n 3 noeol.txt
wc a.txt b.txt; wc -l a.txt; wc -w < a.txt; wc -c a.txt; wc -m utf8.txt; wc -L a.txt; wc -l a.txt b.txt; cat a.txt | wc
wc empty.txt; wc -l noeol.txt; cat a.txt b.txt | wc -lw
nl a.txt; nl -b a blank.txt; nl -w 3 -s ': ' a.txt; nl blank.txt
fold -w 7 a.txt; fold -s -w 10 long.txt; echo abcdefghij | fold -w3
expand tabs.txt; expand -t 4 tabs.txt; unexpand -a spaces.txt; unexpand spaces.txt; printf 'a\tb\n' | expand -t2
seq 5; seq 2 6; seq 1 2 9; seq 5 -1 1; seq -w 8 11; seq -s, 1 5; seq 0.5 0.5 2; seq -f '%03g' 1 3; seq 10 1
yes | head -3; yes a b | head -2
seq 3 | tee x.out; cat x.out; seq 4 5 | tee -a x.out > /dev/null; cat x.out
paste a.txt b.txt; paste -d, a.txt b.txt; paste -s a.txt; paste -s -d'+' nums.txt; seq 6 | paste - - -; paste -d ':;' a.txt b.txt nums.txt
comm s1.txt s2.txt; comm -12 s1.txt s2.txt; comm -3 s1.txt s2.txt; comm -23 s1.txt s2.txt
base64 a.txt; base64 -w 20 long.txt; base64 -w0 bin.dat; echo; base64 a.txt | base64 -d; echo 'aGVsbG8=' | base64 -d
strings bin.dat; strings -n 8 bin.dat
column -t words.txt; column -t -s: passwd.txt

# ---- sort, uniq, cut, tr
sort words.txt; sort -r words.txt; sort -u words.txt; sort -n nums.txt; sort -rn nums.txt; sort -k2 words.txt; sort -k2,2 -k1,1r words.txt; sort -t: -k3 -n passwd.txt
sort -t: -k3,3nr passwd.txt; sort -f case.txt; sort -b spaces.txt; sort -h sizes.txt; sort -V vers.txt; sort -c words.txt 2>/dev/null; echo $?; sort -c s1.txt; echo $?
sort -o words.txt words.txt; cat words.txt; sort words.txt a.txt | head -4; sort -k1.2,1.3 words.txt; sort -s -k2,2 words.txt; sort -m s1.txt s2.txt; sort -n -k2 kv.txt; sort -k2n kv.txt; sort -g floats.txt
printf 'b\0a\0c\0' | sort -z | od -c; printf '3\n1\n2' | sort; sort -d case.txt; sort -uf case.txt; sort -un nums.txt; sort --reverse --numeric-sort nums.txt
uniq dup.txt; uniq -c dup.txt; uniq -d dup.txt; uniq -u dup.txt; uniq -i case.txt; uniq -f1 kv.txt; uniq -s 2 dup.txt; uniq -w 1 dup.txt; uniq dup.txt out.txt; cat out.txt
cut -d: -f1 passwd.txt; cut -d: -f1,3 passwd.txt; cut -d: -f2- passwd.txt; cut -c1-3 a.txt; cut -c 2 a.txt; cut -c-2,5- a.txt; cut -b1-2 a.txt; cut -d' ' -f2 -s words.txt; cut -d: -f1,3 --output-delimiter='|' passwd.txt; cut -c1-3 a.txt --complement
tr a-z A-Z < a.txt; tr -d aeiou < a.txt; tr -s ' ' < spaces.txt; tr -cd '0-9\n' < words.txt; tr '[:lower:]' '[:upper:]' < a.txt; tr -s '\n' < blank.txt; echo a-b | tr '\-' _; echo hello | tr 'a-y' 'b-z'; echo abc | tr abc x; tr -c 'a-z\n' '*' < words.txt; echo 'a\b' | tr '\\' /; echo tab | tr a '\t'; echo aabbcc | tr -ds a b; echo xyz | tr '\170' Q
shuf nums.txt | sort -n; shuf -i 1-10 | sort -n; shuf -n 2 nums.txt | wc -l; shuf -e a b c | sort

# ---- grep
grep a a.txt; grep -n o a.txt; grep -c a a.txt; grep -v a a.txt; grep -i HELLO a.txt; grep -l hello a.txt b.txt; grep -L hello a.txt b.txt; grep -q hello a.txt; echo $?; grep zzz a.txt; echo $?
grep hello a.txt b.txt; grep -h hello a.txt b.txt; grep -H hello a.txt; grep -o 'l*o' a.txt; grep -w is long.txt; grep -x 'hello world' a.txt; grep -E 'hello|quick' a.txt; grep 'hello\|quick' a.txt; grep -F '.*' re.txt; grep -e hello -e quick a.txt
grep -A1 hello a.txt; grep -B1 fox a.txt; grep -C1 quick a.txt; grep -n -A1 b dup.txt; grep -r hello .| sort; grep -rl hello . | sort; grep -rn needle d1 | sort; grep -r --include='*.c' int . | sort; grep -rh needle d1 | sort; grep -r --exclude='*.c' needle d1 | sort; grep -c '' a.txt noeol.txt empty.txt
grep '[[:digit:]]' words.txt; grep '^[a-c]' words.txt; grep '\bfox\b' a.txt; grep '\<fox\>' a.txt; grep 'l\{2\}' a.txt; grep -E 'l{2}' a.txt; grep -E '(a|b)c?' words.txt; grep -E '^(.)(.).*\2\1$' pal.txt; grep '\(.\)\1' a.txt; grep '\.' re.txt; grep '[.]' re.txt; grep 'a*' empty.txt; echo $?; grep '' blank.txt | wc -l; grep -m 2 a words.txt; grep -s x nothere; echo $?; grep -f pats.txt a.txt; grep needle bin.dat; echo $?; grep -a needle bin.dat | od -c | head -3; grep -on o a.txt; grep -b fox a.txt; grep '\w\+' -o a.txt | head -3; grep -E '\s' -c a.txt; grep é utf8.txt; grep -o 'n.r' utf8.txt; grep -i É utf8.txt; echo aXbX | grep -o '[^X]*X'; grep -z hello a.txt | tr '\0' Z
egrep 'x|h' a.txt; fgrep 'a.b' re.txt; ls | grep -v txt; grep -nH hello a.txt b.txt; grep -vc a a.txt; grep -E '' a.txt; grep -- -x re.txt; echo "a b" | grep -E 'a +b'; echo 'ab' | grep -E 'a{0,1}b'; printf 'one\r\n' | grep -c 'one.$'; grep -ho 'needle[0-9]*' -r d1 | sort; grep -E 'a|' a.txt | wc -l; grep -xF 'hello world' a.txt; grep -wo is long.txt | wc -l; grep --color=never fox a.txt; grep -i -w FOX a.txt

# ---- sed
sed s/hello/bye/ a.txt; sed 's/o/0/g' a.txt; sed 's/o/0/2' a.txt; sed -n 2p a.txt; sed 2d a.txt; sed '2,3d' nums.txt; sed -n '/quick/p' a.txt; sed '/quick/d' a.txt; sed -n '$p' a.txt; sed '1!d' a.txt; sed -n '2,$p' a.txt; sed '2q' a.txt; sed -n '$=' a.txt; sed = a.txt
sed 's/\(h\)\(e\)/\2\1/' a.txt; sed -E 's/(h)(e)/\2\1/' a.txt; sed 's/hello/[&]/; s/fox/\&/' a.txt; sed 's|/|-|g' paths.txt; sed 's/a/b/I' case.txt; sed -e 's/a/1/' -e 's/b/2/' words.txt; sed '1i\top' a.txt; sed '1a\after' a.txt; sed '2c\changed' a.txt; sed '$a end' a.txt; sed '1i before' a.txt; sed '/fox/{s/fox/cat/;s/quick/slow/}' a.txt; sed 'y/abc/xyz/' a.txt
sed -n 'l' tabs.txt; sed 'N;s/\n/+/' a.txt; sed '$!N;$!D' a.txt; sed -n '1!G;h;$p' a.txt; sed ':a;N;$!ba;s/\n/,/g' a.txt; sed '/^$/d' blank.txt; sed 's/^[ \t]*//' spaces.txt; sed 's/[^,]*,//' csv.txt; sed -n '/one/,/three/p' numw.txt; sed '/one/,/three/d' numw.txt; sed -n '/two/,+1p' numw.txt; sed -n '1~2p' nums.txt; sed '0~2d' nums.txt; sed -n '2{p;q}' a.txt; sed 's/x*/-/g' ab.txt; sed 's/b*/X/2' ab.txt
sed -i s/hello/bye/ a.txt; cat a.txt; sed -i.bak s/a/A/ b.txt; cat b.txt b.txt.bak; sed -f script.sed a.txt; sed --expression='s/a/b/' a.txt; sed -s -n '$p' a.txt b.txt; sed -n '$p' a.txt b.txt; echo 'a/b' | sed 's/\//|/'; echo abc | sed 's/b/\n/'; echo a.b | sed 's/\./\t/'; sed 's/o$/!/' a.txt; sed 's/\bfox\b/X/' a.txt; echo aaa | sed 's/a/b/w w.out'; cat w.out; sed 'r b.txt' a.txt | head -4; sed '/hello/r b.txt' a.txt; sed 's/hello/x/;t;s/$/ no/' a.txt; sed 's/hello/x/;T;s/$/ yes/' a.txt; sed '/quick/b;s/$/ nq/' a.txt; echo hello | sed 's/.*/\u&/;s/$/ \U&x/'; echo hello world | sed -E 's/(\w+) (\w+)/\u\1 \U\2\E!/'; sed -n '/fox/=' a.txt; sed 5q nums.txt; sed -n 'x;p' a.txt; sed 'G' a.txt; echo a | sed 'q5'; echo $?; sed -z 's/\n/;/g' a.txt; echo; sed 's/a\|b/X/g' ab.txt; echo 'x+y' | sed 's/+/ /'; echo 'x+y' | sed -E 's/\+/ /'; printf 'a\nb' | sed 's/b/c/'; sed --version >/dev/null; echo $?
echo 'key = value' | sed -n 's/^ *\([^= ]*\) *= *\(.*\)$/\1:\2/p'; echo '#define X 1' | sed -n 's/^#define[ 	]\{1,\}\([A-Z]*\).*/\1/p'; echo "s'q" | sed "s/'/\"/"; sed -e '/a/!d' -e 's/a/&&/' words.txt; sed '1,/b/d' dup.txt; sed 's/[/]/x/g' paths.txt; echo abcd | sed 's/\(b\|c\)*/<&>/g'; sed '2,1p' -n nums.txt; sed 's/a/\
/' ab.txt | head -3; sed -n '/a/{/b/p;}' ab.txt; sed '$d' a.txt; sed -e 1d -e '$d' nums.txt; sed 's/.\{3\}/&\n/g' ab.txt; echo one two | sed 's/\([a-z]*\) \([a-z]*\)/\2 \1/'; echo aXbXc | sed 's/X/-/g;s/-/+/2'; sed 'a\' /dev/null; echo '[x]' | sed 's/[][]//g'; echo 'a]b' | sed 's/[]]/-/'; echo a1b22 | sed 's/[0-9][0-9]*/N/g'

# ---- awk
awk '{print $1}' words.txt; awk '{print $NF, NF, NR}' a.txt; awk -F: '{print $1 "-" $3}' passwd.txt; awk 'NR==2' a.txt; awk '/fox/' a.txt; awk 'END{print NR}' a.txt; awk 'BEGIN{print 1+2*3, 7/2, 7%3, 2^10, -3}'; awk '{s+=$1} END{print s, s/NR}' nums.txt; awk 'BEGIN{x["a"]=1;x["b"]=2;for(k in x)print k,x[k]}'
awk '{c[$1]++} END{for(k in c)print k, c[k]}' words.txt | sort; awk 'BEGIN{printf "%d %5.2f %s %c %x %05d|%-5s|%5s|\n", 42.9, 3.14159, "str", 65, 255, 42, "ab", "cd"}'; awk 'BEGIN{print length("hello"), substr("hello",2,3), index("hello","l"), toupper("abc"), tolower("ABC")}'; awk 'BEGIN{n=split("a:b:c",p,":");print n,p[1],p[3]}'; awk '{gsub(/o/,"0");print}' a.txt; awk '{sub(/l+/,"[&]");print}' a.txt; awk 'BEGIN{if(match("foobar",/o+/))print RSTART,RLENGTH}'; awk 'BEGIN{print sprintf("%03d",7)}'; awk '$2>2' kv.txt; awk '$1=="b"{print $2}' kv.txt; awk 'BEGIN{OFS="-"}{$1=$1;print}' words.txt; awk '{$2="X";print}' words.txt; awk '{$5="five";print;print NF}' words.txt | head -4
awk 'function f(n){return n<2?n:f(n-1)+f(n-2)} BEGIN{print f(18)}'; awk 'function add(a,k){a[k]=1} BEGIN{add(z,"q");for(i in z)print i}'; awk 'BEGIN{while(i<3){i++;if(i==2)continue;print i}}'; awk 'BEGIN{do{print i++}while(i<3)}'; awk 'BEGIN{for(i=0;i<5;i++){if(i==3)break;print i}}'; awk 'BEGIN{print length()}' ; awk '{print length}' a.txt; awk 'BEGIN{"echo hi"|getline x;print x}'; awk 'BEGIN{while((getline l<"a.txt")>0)n++;print n}'; awk 'NR==1{getline;print}' a.txt; awk 'BEGIN{print "b\na"|"sort";close("sort");print "done"}'; awk 'BEGIN{print "x">"awk.out";close("awk.out");while((getline l<"awk.out")>0)print l}'; awk 'NR==2,NR==3' nums.txt; awk '/one/,/three/' numw.txt; awk -v a=5 -v b='x\ty' 'BEGIN{print a+1,b}'; awk '{print v,$1}' v=1 a.txt v=2 b.txt; awk 'FNR==1{print FILENAME}' a.txt b.txt
awk 'BEGIN{print 1==1.0, "a"<"b", "10"<"9", 10<9, "abc"~/b/, "abc"~"^a", !0, !"", !"a"}'; echo '10 9' | awk '{print ($1<$2), ($1<"9")}'; awk 'BEGIN{print 1e6, 1e20, 0.1, 100000000, 123456789012, 1/3, 1e-5}'; awk 'BEGIN{x=5;print x++ + ++x, x--, --x}'; awk 'BEGIN{a="x";a=a "y" 1+1;print a}'; awk 'BEGIN{print 1 " " 2, 3}'; awk 'BEGIN{print (1,2) in a;a[1,2]=3;print (1,2) in a;delete a[1,2];print length(a)}'; awk 'BEGIN{print substr("hello",0), substr("hello",-1,3), substr("hello",4,99), substr("hello",10)"."}'; awk 'BEGIN{print index("abc",""), int(-3.7), int("12abc")}'; awk 'BEGIN{exit 3} END{print "end"}'; echo $?; awk 'BEGIN { print -2^2, 2^3^2, 2**3 }'; awk 'BEGIN{print 5 " " -1}'; awk 'BEGIN{$0="a b c";print NF,$2;$3="";print;NF=2;print}'; awk 'BEGIN{RS=""}{print NR": "$1; print NF}' paras.txt; awk 'BEGIN{RS="";FS="\n"}{print $1"|"$2}' paras.txt; awk 'BEGIN{RS=";"}{print}' semi.txt; awk -F'[:,]' '{print $2}' mix.txt; awk -F'\t' '{print $2}' tabs.txt; awk -F '' '{print $2}' ab.txt; awk -Ft '{print $1}' tabs.txt; awk -F'|' '{print $2}' pipe.txt; awk -F. '{print $1}' re.txt
awk 'BEGIN{s="aaa";print gsub(/a/,"b",s),s;t="hello";gsub(/l/,"[&\\&]",t);print t;u="abc";gsub(//,"-",u);print u;v="abc";gsub(/x*/,"-",v);print v}'; awk 'BEGIN{print toupper(substr("word",1,1)) substr("word",2)}'; awk '!seen[$0]++' dup.txt; awk 'length>12' a.txt; awk 'NF{print $1}' blank.txt; awk '{a[NR]=$0}END{for(i=NR;i>0;i--)print a[i]}' a.txt; awk 'BEGIN{if(!("x" in a))print "no";a["x"];if("x" in a)print "yes"}'; awk 'BEGIN{print substr("héllo",2,1), length("héllo"), toupper("abcß")}'; awk 'BEGIN { x = "A" ; y = x == "A" ? "yes" : "no" ; print y }'; awk '{ if ($2 > 2) print "big"; else print "small" }' kv.txt; awk '{ if ($2 > 2)
print "big"
else
print "small" }' kv.txt; awk 'BEGIN{printf "%s\n", 3.0; printf "%d%%\n", 50; printf("%s-%s\n", "a", "b"); printf "%*d|\n", 5, 42; printf "%.3s|\n", "abcdef"; printf "%i\n", "0x1A"; printf "%e %g %G\n", 12345.678, 0.0001234, 1e-10; printf "%u %o\n", 8, 8; printf "%c%c\n", "hello", 256+65}' | head -8; awk 'BEGIN{print length(12345), 1 == "1", "a" "b" == "ab"}'; awk '{ nlines++ } ; END { print nlines }' a.txt; awk -f prog.awk a.txt; awk 'BEGIN{getline;print "got " $0}' a.txt; awk 'BEGIN{printf "a" "b" "\n"; print "a", "b" > "/dev/stdout"}'; awk 'BEGIN{print "to err" > "/dev/stderr"}' 2>&1; awk 'BEGIN { a = 1; a += a += 2; print a; b[1]=1; b[1]++; b[1]*=4; print b[1]; c = d = 4; print c d }'; awk 'BEGIN{print substr("hello", 2)}{print > "/dev/null"}' a.txt; awk '/a/&&/b/||/fox/' a.txt ab.txt; awk 'BEGIN{print index("foobar","bar") ? "in" : "out"; print 1>2 ? "x" : "y"}'; cat 2 2>/dev/null; awk 'BEGIN{print(1>2)?"x":"y"}'; awk 'BEGIN{x["a"]; delete x; print length(x)}'; awk 'BEGIN{print strftime("%Y",0,1)}' | cut -c1-2; awk 'BEGIN{print gensub(/(a)(b)/,"\\2\\1","g","abab")}' ; awk 'BEGIN{print "a\/b"; print "tab\there"}' 2>/dev/null; awk 'NR>1{print prev}{prev=$0}' a.txt; awk 'BEGIN{print length(x)}'; awk '$1 ~ /^[bc]/ {n++} END {print n+0}' words.txt; awk '{print $(NF-1)}' kv.txt; awk '{ $0 = tolower($0); print $1 }' case.txt; awk 'BEGIN { while (("echo a b; echo c d") | getline > 0) print $2 }'; awk 'BEGIN{print "010"+0, 1e3, .5, 5.}'; awk 'BEGIN { for (;;) { if (++n > 4) break }; print n }'; awk 'BEGIN{printf "%5s|%-5d|%+d\n","é",3,4}'; awk '{print NR ": " $0 > ("out" NR ".txt")}' a.txt; cat out1.txt out2.txt; awk 'BEGIN{"date +%Y"|getline y; print (y>2000)}'; awk 'BEGIN { regex="^h"; if ("hello" ~ regex) print "dyn" }'; awk 'BEGIN{print system("exit 3")}'; awk 'BEGIN{print substr("x",1,0) "|"; print -0, 0*-1}' | head -1; awk 'BEGIN{print 1,2 > "/dev/stdout"}'; awk '
BEGIN { x = 1 } # comment
# another
{ y += x }
END { print y }' a.txt; awk 'func g(a) { a[1] = 5 } BEGIN { g(arr); print arr[1] }'; awk 'BEGIN { print length("a" "bc"); print "x" > "/dev/null"; print !x + 1; print 1 - 1, 1 -1, "a" > "/dev/stdout" }'; awk 'BEGIN{print substr("hello",1.5,2.3)}'; echo "a b" | awk '{ $3 = "c" } 1; { NF = 1; print }'; awk '{ print } /quick/ { exit }' a.txt; echo 5 apples | awk '{ if ($1 == 5) print "five"; if ($1 == "5") print "5str" }'

# ---- diff and cmp
diff a.txt a.txt; echo $?; diff a.txt b.txt; echo $?; diff -u0 a.txt b.txt | tail -n +3; diff -q a.txt b.txt; diff -u a2.txt a3.txt | tail -n +3; diff a2.txt a3.txt; diff -r t1 t2; echo $?; diff -rq t1 t2; diff -b sp1.txt sp2.txt; echo $?; diff -w sp1.txt sp2.txt; echo $?; diff -i case.txt case2.txt; echo $?; diff empty.txt a.txt; diff a.txt empty.txt; diff noeol.txt eol.txt; diff -u noeol.txt eol.txt | tail -n +3; diff -N missing.txt a.txt; echo $?; diff -s a.txt a.txt; diff - a.txt < a.txt; echo $?; diff -U1 a2.txt a3.txt | tail -n +3; diff -B blank.txt blank2.txt; echo $?
cmp a.txt a.txt; echo $?; cmp a.txt b.txt; echo $?; cmp -s a.txt b.txt; echo $?; cmp -l ab.txt ab2.txt

# ---- xargs
seq 5 | xargs; seq 5 | xargs -n 2; seq 3 | xargs -I{} echo 'n{}'; echo 'a "b c" d' | xargs -n1; printf 'a b\0c' | xargs -0 -n1; echo | xargs echo x; echo | xargs -r echo x; printf 'x\ny\n' | xargs -I % sh -c 'echo %-%'; echo a b | xargs -t echo 2>&1; seq 3 | xargs -P 3 -n 1 | sort; printf "it's" | xargs 2>/dev/null; echo $?; echo 1 | xargs sh -c 'exit 3'; echo $?; seq 100 | xargs -n 30 echo | wc -l; echo "a\\ b" | xargs -n1; seq 4 | xargs -L 2 echo; printf 'a,b,c' | xargs -d, -n1

# ---- od, xxd, hexdump
od ab.txt; od -c ab.txt; od -x ab.txt; od -A n -t x1 bin.dat | head -3; od -An -tu1 ab.txt; od -t x1z ab.txt; od -N 4 -t x4 bin.dat; od -j 2 -c ab.txt; od -b ab.txt; od -d ab.txt; od -A x -t x1 -v zeros.dat | tail -2; od -t x1 zeros.dat; od -An -td4 -N8 bin.dat; od -An -v -tx1 -N20 bin.dat; od -An -N2 -i bin.dat; od -tc -An ab.txt
xxd ab.txt; xxd bin.dat | head; xxd -p ab.txt; hexdump -C bin.dat | head -5; hexdump -C zeros.dat; hexdump -C ab.txt; hexdump ab.txt; hexdump -n 4 -C bin.dat

# ---- files
ls; ls -a; ls -A; ls -1; ls d1; ls -d d1; ls a.txt b.txt; ls -r; ls -R d1; ls missing; echo $?; ls -F | cat; ls -p | cat; ls d1 t1; ls -S *.txt | head -3; ls -m | head -2; ls -Q a.txt
ls -l a.txt | cut -c1-10; ls -ln a.txt | awk '{print $1,$2,$3,$4,$5,$9}'; ls -l d1/link | awk '{print $1,$9,$10,$11}'; ls -lh big.dat | awk '{print $5}'; ls -s a.txt | awk '{print $2}'; ls -l | awk '{print $1,$2,$5,$9}'; ls -tr times | head; ls -t times; ls -i a.txt | awk '{print $2}'; ls -l --time-style=+%Y a.txt | awk '{print $6}'; ls -ld d1 | cut -c1; ls -X *.txt *.c 2>/dev/null | head -3; ls -v ver; ls -U d1 | sort; ls -lL d1/link | cut -c1; ls -a d1; ls -c a.txt; ls -la d1 | wc -l
cp a.txt c.txt; cat c.txt; cp a.txt b.txt d1; ls d1; cp -r d1 d3; ls -R d3; cp d1 d4; echo $?; cp -a d1 d5; readlink d5/link; cp missing x; echo $?; cp a.txt a.txt; echo $?; cp -v a.txt z.txt; cp -n b.txt a.txt; cat a.txt; cp -t d1 a.txt; cp -rT d1 d6; ls d6; cp -L d1/link l.txt; test -L l.txt; echo $?; cp -P d1/link l2; test -L l2; echo $?; cp -p a.txt p.txt; stat -c '%Y %a' p.txt; cp -f a.txt ro.txt; cat ro.txt; cp -u old.txt a.txt; cat a.txt; cp -r d1 d1/sub 2>/dev/null; echo $?; cp --parents d1/x.c d7 2>/dev/null; echo $?
mv a.txt q.txt; ls a.txt q.txt; mv q.txt b.txt d1; ls d1; mv d1 d9; ls d9; mv -v d9 d8; mv missing x; echo $?; mv -n d8/a.txt re.txt 2>/dev/null; mv d8 d8/in; echo $?; mv -T t1 t9; ls t9; mv -t t2 nums.txt; ls t2; mv nums2 nums3; echo $?
rm a.txt; ls a.txt; rm missing; echo $?; rm -f missing; echo $?; rm d1; echo $?; rm -r d1; ls; rm -rf t1 t2 missing; ls; rm -v b.txt; mkdir e; rm -d e; ls e; rm -f; echo $?; ln -s big.dat lk; rm lk; ls big.dat; mkdir k; ln -s ../times k/l; rm -r k; ls times; rm -r .; echo $?; rm -rf ..; echo $?; ls | head -3
mkdir x y; ls -d x y; mkdir x; echo $?; mkdir -p x/a/b/c; ls -R x; mkdir -p x; echo $?; mkdir -m 700 pm; stat -c %a pm; mkdir -v vv; rmdir y; ls y; rmdir x; echo $?; rmdir -p x/a/b/c; ls x; mkdir -p a.txt/b; echo $?; mkdir -m u=rwx,go= pn; stat -c %a pn; mkdir -pv n1/n2
ln a.txt hl; stat -c %h a.txt; ln -s a.txt sl; readlink sl; ln -s a.txt sl; echo $?; ln -sf b.txt sl; readlink sl; ln -s missing dangling; ls dangling; cat dangling; echo $?; ln a.txt b.txt; echo $?; ln -sv a.txt sm; ln -s ../a.txt d1/up; cat d1/up; ln -sfn d1 dl; ln -sfn t1 dl; readlink dl; ln -srf d1/x.c rel; readlink rel; link a.txt hl2; unlink hl2; ls hl2; ln -s /tmp -t d1; ls -d d1/tmp
chmod 600 a.txt; stat -c %a a.txt; chmod u+x a.txt; stat -c %A a.txt; chmod go=r a.txt; stat -c %a a.txt; chmod a-w,u+w a.txt; stat -c %a a.txt; chmod +x a.txt; stat -c %a a.txt; chmod -R 755 d1; stat -c '%a %n' d1/*; chmod 4755 a.txt; stat -c %A a.txt; chmod u-s,+t a.txt; stat -c %A a.txt; chmod g=u a.txt; stat -c %a a.txt; chmod zzz a.txt; echo $?; chmod -R u+rwX,go-w t1; stat -c '%a %n' t1 t1/*; chmod 1777 d1; stat -c %A d1; chmod = b.txt; stat -c %a b.txt; chmod --reference=a.txt b.txt 2>/dev/null; echo $?; chmod o+t d1; chmod -v 644 a.txt; chmod -c 644 a.txt
touch new; stat -c %s new; touch -d '2020-01-02 03:04:05' new; stat -c %y new | cut -c1-19; touch -r a.txt new; stat -c %Y new; touch -c nope; ls nope; touch -t 202001020304.05 new; stat -c %y new | cut -c1-19; touch -d @86400 new; stat -c %Y new; touch -m -d @5 a.txt; stat -c %Y a.txt; touch missing/x; echo $?; touch -d '2020-01-02' new; date -r new +%F
stat -c '%n %s %F %h %u %g %a' a.txt d1 d1/link; stat -L -c %F d1/link; stat -c '%N' d1/link; stat missing; echo $?; stat -c '%s%%' a.txt; stat --format=%s a.txt; stat --printf='%s\n' a.txt
du -s d1 >/dev/null; echo $?; du -b a.txt; du -sb d1/sub; du -a d1 | cut -f2 | sort; du d1 | cut -f2; du -d0 d1 | cut -f2; du -c a.txt b.txt | cut -f2; du --apparent-size -b big.dat; du -sh big.dat | cut -f2; du missing; echo $?; df . >/dev/null; echo $?; df -h / | wc -l
basename /a/b/c.txt; basename /a/b/c.txt .txt; basename a/; basename /; basename -a x/y z/w; basename -s .c q/a.c b.c; dirname /a/b/c; dirname a; dirname /; dirname a/b/; dirname //x; dirname a/b c/d; basename ''; dirname ''; dirname a//b
realpath .; realpath d1/link; realpath missing; realpath missing/x; echo $?; readlink -f d1/link; readlink d1/link; readlink a.txt; echo $?; readlink -f d1/../a.txt; realpath -s d1/link; readlink -f missing; realpath --relative-to=d1 t1; readlink -n d1/link; echo; readlink -e missing; echo $?; realpath -m x/y/../z
mktemp -d -p . tmp.XXXX | cut -c1-6; mktemp ./f.XXXXXX | wc -c; mktemp -u | cut -c1-9; ls -d tmp.* | wc -l; mktemp --suffix=.txt ./g.XXXX | wc -c; test -s "$(mktemp)"; echo $?; mktemp bad; echo $?; stat -c %a "$(mktemp)" "$(mktemp -d)"
truncate -s 3 a.txt; cat a.txt; echo; truncate -s 10 a.txt; wc -c < a.txt; truncate -s +5 a.txt; wc -c < a.txt; truncate -s 1K nn; wc -c < nn; truncate -c -s 5 nope; ls nope; fallocate -l 100 fa; wc -c < fa; truncate -s -500 nn; wc -c < nn; truncate -r nn a.txt; wc -c < a.txt
dd if=nums.txt bs=2 count=3 2>/dev/null; dd if=nums.txt bs=1 skip=2 count=4 2>/dev/null; dd if=/dev/zero of=z bs=1k count=4 2>/dev/null; wc -c < z; echo XY | dd of=z bs=1 seek=10 conv=notrunc 2>/dev/null; od -c z | head -3; dd if=a.txt bs=4 conv=ucase 2>/dev/null; echo abc | dd status=none; dd if=a.txt of=/dev/null 2>&1 | head -2; dd if=big.dat bs=1M iflag=fullblock status=none | cksum; printf 'ab' | dd bs=4 conv=sync status=none | od -c; dd if=nums.txt ibs=3 obs=5 status=none | head -2; dd if=/dev/zero bs=1 count=0 seek=100 of=sparse status=none; wc -c < sparse
install -m 755 a.txt ex; stat -c %a ex; install -d i1/i2; ls i1; install -D a.txt i3/i4/f; cat i3/i4/f; install -t i1 a.txt b.txt; ls i1; install a.txt b.txt i3; ls i3; stat -c %a i3/a.txt; install -d -m 700 i5; stat -c %a i5; install -c -m 644 a.txt i5/; ls i5; install -v a.txt vv | wc -l
split -l 2 nums.txt; ls x*; cat xaa; split -b 100 long.txt part.; ls part.*; cat part.* | cmp - long.txt; split -d -a 3 -l 5 nums.txt n; ls n0*; split -n 2 nums.txt h 2>/dev/null; echo $?; split -l 4 - s. < nums.txt; ls s.*
mkfifo ff; stat -c %F ff; (echo through > ff &); cat ff; mkfifo ff; echo $?; mkfifo -m 600 fg; stat -c %a fg; mknod fh p; stat -c %F fh; sync; echo $?

# ---- find
find . | sort; find d1 -name '*.c'; find . -type d | sort; find . -type f -name 'a*' | sort; find . -maxdepth 1 -name '*.txt' | sort | head -3; find d1 -type l; find . -size +100k; find . -empty | sort; find d1 -exec echo {} \; | sort; find d1 -type f -exec echo {} + | tr ' ' '\n' | sort; find . -name '*.c' -o -name '*.sed' | sort; find d1 ! -name '*.c' | sort; find . -iname 'A.TXT'; find d1 -mindepth 1 | sort; find . -newer old.txt -name 'a.txt'; find . -path './d1/*' | sort; find d1 -print0 | tr '\0' ' ' | wc -w; find . -name d1 -prune -o -name '*.c' -print | sort
find d1 -name '*.c' -delete; find d1 | sort; find missing; echo $?; find . -perm 644 -name a.txt; find . -perm -u+w -name b.txt; find . -perm /111 -type f | sort; find a.txt; find . -maxdepth 1 -type f \( -name 'a*' -o -name 'b*' \) | sort; find d1 -printf '%f %s %y\n' | sort; find . -regex '.*/a[.]txt'; find . -type f -size 0 | sort; find . -size -2c -type f | sort; find . -name a.txt -quit -print; find . -mtime +1000 -type f | sort; find . -links +1 -type f; find t1 t2 -type f | sort; find . -name '*.txt' -exec grep -l needle {} + | sort; find d1 -type d -exec sh -c 'echo dir "$1"' _ {} \; | sort; find . -user 1000 -name a.txt; find -name a.txt; find . -wholename ./a.txt; find d1 -depth | tail -1; find . -false; find . -maxdepth 0; find d1 -samefile d1/x.c; find . -name 'a.txt' -ls | wc -l; find . -type f,d -name 'd*' | sort; find . -not -type d -a -name 'a.*'

# ---- checksums and archives
md5sum a.txt b.txt; sha1sum a.txt; sha224sum a.txt; sha256sum big.dat; sha384sum a.txt; sha512sum a.txt; cat a.txt | sha256sum; md5sum < a.txt; sha256sum a.txt b.txt > s; sha256sum -c s; echo $?; echo x >> a.txt; sha256sum -c s 2>/dev/null; echo $?; sha256sum -c --quiet s 2>/dev/null; sha256sum --status -c s; echo $?; md5sum missing; echo $?; sha256sum -b a.txt; md5sum --check /dev/null 2>/dev/null; echo $?
gzip -c a.txt | gzip -dc; gzip a.txt; ls a.txt*; gzip -d a.txt.gz; cat a.txt; gzip -k b.txt; ls b.txt*; zcat b.txt.gz; gunzip -c b.txt.gz; gzip -t b.txt.gz; echo $?; gzip -9 < big.dat | gunzip | cksum; echo bad | gzip -dc 2>/dev/null; echo $?; gzip missing 2>/dev/null; echo $?; gzip -c a.txt b.txt | zcat; gzip -1c big.dat | /usr/bin/gzip -dc | cksum; /usr/bin/gzip -9c big.dat | gunzip -c | cksum; gzip empty.txt; zcat empty.txt.gz | wc -c; gunzip -k empty.txt.gz 2>/dev/null; echo $?; /usr/bin/gzip -c a.txt | head -c 20 | gzip -d >/dev/null 2>&1; echo $?
tar cf t.tar a.txt d1; tar tf t.tar; mkdir o; tar xf t.tar -C o; ls -R o; cat o/a.txt; tar czf t.tgz d1 a.txt; tar tzf t.tgz; tar tf t.tgz; /usr/bin/tar tzf t.tgz; mkdir o2; /usr/bin/tar xzf t.tgz -C o2; diff -r d1 o2/d1; echo $?; /usr/bin/tar czf h.tgz d1 t1; mkdir o3; tar xzf h.tgz -C o3; diff -r d1 o3/d1; echo $?; tar xOf t.tar a.txt; tar cf - d1 | tar tf - ; tar -xzf h.tgz --strip-components=1 -C o; ls o; tar czf e.tgz --exclude='*.c' d1; tar tf e.tgz; tar xf missing.tar 2>/dev/null; echo $?; tar cvf v.tar a.txt b.txt; tar xvf v.tar -C o; tar tvf v.tar | awk '{print $1,$3,$6}'; tar -C d1 -cf c.tar x.c; tar tf c.tar; tar xf t.tar a.txt; echo $?; tar xf t.tar nosuch 2>/dev/null; echo $?; tar cJf t.txz a.txt && tar tf t.txz; tar --zstd -cf t.zst a.txt && tar tf t.zst; tar cf l.tar $LONG && tar tf l.tar && /usr/bin/tar tf l.tar && mkdir o4 && tar xf l.tar -C o4 && find o4 -type f; /usr/bin/tar cf l2.tar $LONG; tar tf l2.tar; /usr/bin/tar --format=pax -cf p.tar $LONG a.txt; tar tf p.tar; tar rf t.tar b.txt 2>/dev/null; echo ok
/usr/bin/unzip -v >/dev/null; unzip -l z.zip | tail -1 | awk '{print $2,$3}'; unzip -q z.zip -d uz; ls -R uz; cat uz/a.txt; unzip -p z.zip a.txt; unzip -qo z.zip -d uz; echo $?; unzip -q z.zip a.txt -d uz2; ls uz2; unzip missing.zip >/dev/null 2>&1; echo $?

# ---- system
uname -m; id -u; id -g; whoami; id -un; id -gn; nproc; hostname; env | grep ^LC_; env -i A=1 B=2 env; env X=5 sh -c 'echo $X'; env -u LC_ALL sh -c 'echo ${LC_ALL-unset}'; printenv LC_ALL; printenv NOPE; echo $?; env nosuchcommand 2>/dev/null; echo $?; tty < /dev/null; echo $?; id -G | wc -w; uname -sm; env - A=1 env
date -u -d @0; date -u -d @86400 +%F; date -u -d '2024-02-29 12:34:56' +'%Y/%m/%d %H-%M-%S %j %a %b'; date -u -d '2024-03-01 -1 day' +%F; date -d 'nonsense' 2>/dev/null; echo $?; date -u -d '2020-01-01' +%s; date -u -r old.txt +%F; date -u -d '2024-02-28 + 2 days' +%F; date +%Y | wc -c; date -u -d @1700000000 -Iseconds; date -u -d @1700000000 -R; date -u -d @1700000000 +%c; date -u -d '2024-05-06T07:08:09Z' +%T; date -u -d @0 '+%e|%k|%I %p|%y|%%|%n|%t|%u %w|%V|%D'; TZ=UTC-2 date -d @0 +%H; date -u -d '1 Jan 2020' +%F; date -u -d @1.5 +%s.%N | cut -c1-5; date -u -d 'yesterday' +%F | wc -c
sleep 0.05; echo $?; timeout 0.2 sleep 5; echo $?; timeout 5 echo ok; timeout 2 sh -c 'exit 4'; echo $?; timeout -s KILL 0.1 sleep 3; echo $?; nice echo n; nice -n 5 nice; nohup echo hi 2>/dev/null; which sh > /dev/null; echo $?; which nosuch 2>/dev/null; echo $?; time true 2>/dev/null; echo $?; setsid echo s; timeout 1 nosuchcommand 2>/dev/null; echo $?; sleep 0.01s 0.01; echo $?; timeout --signal=INT 0.1 sleep 2; echo $?; timeout 0 echo z
factor 1 2 12 97 1001 1000000007 18446744073709551557; expr 1 + 2; expr 7 / 2; expr 5 \* 3; expr abc : 'a\(.\)'; expr abc : 'ab'; expr length hello; expr substr hello 2 3; expr index hello l; expr 1 = 2; echo $?; expr a \< b; expr 5 % 3; expr \( 1 + 2 \) \* 3; expr 1 / 0; echo $?; expr '' \| def; expr 3 \& 0; expr 10 \> 9; expr a = a; expr -5 + 2; expr match abc 'a.'; expr "xfoo" : 'x\(.*\)'; expr 0; echo $?; expr a + 1 2>/dev/null; echo $?; expr 2 - 3; expr 1 '!=' 2; expr 3 \>= 3
sleep 30 & kill $!; wait $!; echo $?; kill -0 $$; echo $?; kill -l 9; kill -l TERM; sleep 31 & kill -9 $!; wait $!; echo $?; /usr/bin/env kill -0 999999 2>/dev/null; echo $?; echo done
file a.txt empty.txt d1 d1/link | cut -d: -f1; cksum a.txt | wc -w; sum_=1; echo $sum_

# ---- echo, printf and test as programs
/usr/bin/env echo -n a; /usr/bin/env echo b; /usr/bin/env printf '%05d|%-4s|%x\n' 42 ab 255; /usr/bin/env test 1 -lt 2; echo $?; /usr/bin/env true; echo $?; /usr/bin/env false; echo $?; /usr/bin/env pwd; /usr/bin/env printf '%s\n' a b; /usr/bin/env test -f a.txt -a -d d1; echo $?

# ---- how configure scripts and makefiles use these tools
echo "$PWD/a.txt" | sed 's,.*/,,'; expr X/a/b/c : 'X\(.*[^/]\)//*[^/][^/]*/*$'; echo conftest.c | sed 's/\.[^.]*$//'; ls -t old.txt a.txt | sed 1q; sed -n '/^# ---/,/^# ===/p' marked.txt; sed '/^[	 ]*VPATH[	 ]*=/d' marked.txt | wc -l; echo 'S["X"]="1"' | awk -F'"' '{print $2, $4}'; tr '\n' ' ' < words.txt; echo; tr -d '\r' < crlf.txt | od -c | tail -2; sort -u words.txt | comm -13 - s1.txt | head -2; cat <<X | tr a b | sed 's/^/> /'
abc
X
find . -name '*.txt' -print0 | xargs -0 cat | wc -c; find . -type f -name '*.c' | xargs grep -h main; cat passwd.txt | cut -d: -f1,3 | sort -t: -k2 -n | head -2; ls -1 | wc -l; ls | head -c 20; echo; cat a.txt b.txt | sort | uniq -c | sort -rn | head -3; awk -F: '{ total += $3 } END { printf "%.2f\n", total / NR }' passwd.txt; paste -d' ' <(seq 3) <(seq 4 6); tar cf - d1 | (mkdir w && cd w && tar xf -) && diff -r d1 w/d1 && echo same; sed -n "$(expr 1 + 1)p" a.txt; dirname "$(realpath a.txt)" | xargs basename
"""

BOX_ONLY = [  # no reference on this machine: the expected output is written here
    (
        "tree d1",
        "d1\n├── data.txt\n├── link -> ../a.txt\n├── sub\n│   └── deep\n│       └── n.txt\n└── x.c\n\n2 directories, 4 files\n",
    ),
    ("tree -L 1 t1", "t1\n├── only1\n├── same\n└── x\n\n0 directories, 3 files\n"),
    ("tree -d d1", "d1\n└── sub\n    └── deep\n\n2 directories\n"),
    (
        "zip -rq n.zip d1 a.txt; /usr/bin/unzip -qq n.zip -d u; diff -r d1/sub u/d1/sub && cmp a.txt u/a.txt && echo same",
        "same\n",
    ),
    (
        "zip -q9 n.zip big.dat; /usr/bin/unzip -tqq n.zip; echo $?; unzip -p n.zip | cmp - big.dat && echo same",
        "0\nsame\n",
    ),
    (
        "calc '2+3*4'; calc 'sqrt(16) + 2^3'; calc '50 + 10%'; calc '0xff'; calc '1/3'",
        "14\n12\n55\n255\n0.333333333333\n",
    ),
    ("calc '1/0' 2>/dev/null; echo $?", "1\n"),
    ("nosuch=1; box nosuch 2>/dev/null; echo $?; box --list | wc -l | awk '{print ($1 > 130)}'", "127\n1\n"),
    ("ls --help | head -1; ls --help | grep -c usage", "List files\n1\n"),
    ("crc32 a.txt", None),
    ("ps aux > o; head -1 o | wc -w | awk '{print ($1 > 4)}'; ps -ef > o; echo $?", None),
    (
        "free >/dev/null; echo $?; uptime >/dev/null; echo $?; df -h >/dev/null; echo $?; cal 2024 | head -1 | grep -c 2024",
        None,
    ),
    ("file d1/x.c bin.dat empty.txt z.zip d1; file -b a.txt", None),
]


def make_fixture(d):
    """The directory every case starts in."""
    w = lambda n, s: (d / n).write_bytes(s if isinstance(s, bytes) else s.encode())
    for n in ("d1/sub/deep", "t1", "t2", "times", "ver", "long"):
        (d / n).mkdir(parents=True)
    w("a.txt", "hello world\nthe quick brown fox\njumps over\nthe lazy dog\n")
    w("b.txt", "second file\nhello again\nlast line\n")
    w("blank.txt", "one\n\n\ntwo\n\n\n\nthree\n")
    w("blank2.txt", "one\ntwo\n\nthree\n")
    w("tabs.txt", "a\tb\tc\nlonger\tx\ty\n\tindent\n")
    w("spaces.txt", "        eight\n    four\na  b    c\n  z\n")
    w("nums.txt", "10\n9\n100\n1\n25\n3\n9\n")
    w("noeol.txt", "first\nsecond\nthird")
    w("eol.txt", "first\nsecond\nthird\n")
    w("empty.txt", "")
    w("long.txt", "this is a long line of words that is used to check how lines are folded and it is long\nshort\n" * 3)
    w("words.txt", "banana 3 x\napple 10 y\ncherry 2 z\napple 9 w\nbanana 3 a\n")
    w("case.txt", "Apple\napple\nBanana\nbanana\nAPPLE\n")
    w("case2.txt", "apple\nAPPLE\nbanana\nBANANA\napple\n")
    w("passwd.txt", "root:x:0:0:root\nuser:x:1000:1000:A User\nbin:x:1:1:bin\nmail:x:8:12:Mail\n")
    w("sizes.txt", "10K\n2M\n1G\n512\n3K\n1.5M\n")
    w("vers.txt", "v1.10\nv1.9\nv1.2.3\nv2.0\nv1.2\n")
    w("floats.txt", "1e3\n2.5\n-1\n1e-3\n")
    w("kv.txt", "a 1\nb 3\nc 2\nd 3\ne 10\n")
    w("dup.txt", "a\na\nb\nb\nb\nc\na\n")
    w("s1.txt", "a\nb\nc\nd\n")
    w("s2.txt", "b\nd\ne\n")
    w("re.txt", "a.b\naxb\n.*\n-x\n[z]\n")
    w("pal.txt", "abba\nabcd\nxyzyx\n")
    w("pats.txt", "fox\nlazy\n")
    w("utf8.txt", "naïve café\nnoir élan\nпривет\n日本\n")
    w("paths.txt", "/usr/bin\n/etc/x/y\n")
    w("csv.txt", "a,b,c\n1,2,3\n")
    w("numw.txt", "zero\none\ntwo\nthree\nfour\n")
    w("ab.txt", "aabbab\nxaab\n")
    w("ab2.txt", "aabXab\nxaaY\n")
    w("a2.txt", "".join(f"line {i}\n" for i in range(1, 31)))
    w(
        "a3.txt",
        "".join(f"line {i}\n" for i in range(1, 31) if i not in (4, 20)).replace("line 12\n", "changed\nadded\n"),
    )
    w("sp1.txt", "a b\n c\n")
    w("sp2.txt", "a   b\nc\n")
    w("script.sed", "# comment\ns/hello/bye/\n/fox/ {\n  s/the/THE/\n  p\n}\n$a\\\nthe end\n")
    w(
        "prog.awk",
        "# count words\nfunction max(a, b) {\n    return a > b ? a : b\n}\n{ m = max(m, NF)\n  n += NF }\nEND { print n, m }\n",
    )
    w("paras.txt", "a b\nc d\n\n\ne f\ng\n\nh\n")
    w("semi.txt", "x;y;z")
    w("mix.txt", "a:b,c\nd,e:f\n")
    w("pipe.txt", "a|b|c\n")
    w("crlf.txt", "a\r\nb\r\n")
    w("marked.txt", "x\n# --- start\nVPATH = here\nin\n# === end\ny\n")
    w("old.txt", "old\n")
    w("ro.txt", "read only\n")
    w("bin.dat", bytes(range(256)) + b"\0\0needle text here\0\x01more printable\xff\xfe")
    w("zeros.dat", bytes(200) + b"end")
    w("big.dat", b"".join((b"%d:%d\n" % (i, i * i * 7919 % 10007)) for i in range(20000)))
    w("d1/x.c", "int main(void) { return 0; } // needle1\n")
    w("d1/data.txt", "some data needle2\n")
    w("d1/sub/deep/n.txt", "needle3 deep\n")
    w("t1/same", "s\n")
    w("t2/same", "s\n")
    w("t1/x", "1\n")
    w("t2/x", "2\n")
    w("t1/only1", "o\n")
    w("t2/only2", "o\n")
    w("other.c", "int main(void) { return 1; }\n")
    (d / "d1/link").symlink_to("../a.txt")
    for i, n in enumerate(("first", "second", "third")):
        w("times/" + n, "x")
        os.utime(d / "times" / n, (1000000 + i * 1000,) * 2)
    for n in ("f1", "f2", "f10", "f9"):
        w("ver/" + n, "")
    name = "long/" + "/".join(["directory-with-a-rather-long-name-%d" % i for i in range(4)])
    (d / name).mkdir(parents=True)
    w(name + "/file-with-a-long-name.txt", "long\n")
    for p, _, fs in os.walk(d):
        for f in fs:
            q = pathlib.Path(p) / f
            if "times" not in p and not q.is_symlink():
                os.chmod(q, 0o644)
                os.utime(q, (1700000000,) * 2)
    os.utime(d / "old.txt", (1000000000,) * 2)
    os.chmod(d / "ro.txt", 0o444)
    import zipfile

    with zipfile.ZipFile(d / "z.zip", "w", zipfile.ZIP_DEFLATED) as z:
        for f in ("a.txt", "d1/x.c", "big.dat"):
            z.write(d / f, f)
    os.utime(d / "z.zip", (1700000000,) * 2)
    return name + "/file-with-a-long-name.txt"


def run(script, box, fixture, links, long_name):
    path = "/box" if box else "/usr/bin"
    cmd = [
        "bwrap",
        "--ro-bind",
        "/",
        "/",
        "--dev",
        "/dev",
        "--proc",
        "/proc",
        "--tmpfs",
        "/tmp",
        "--ro-bind",
        str(fixture),
        "/tmp/fixture",
        "--dir",
        "/tmp/w",
        "--unshare-pid",
        "--unshare-net",
        "--unshare-ipc",
        "--die-with-parent",
        "--new-session",
        "--clearenv",
        "--setenv",
        "LC_ALL",
        "C.UTF-8",
        "--setenv",
        "TZ",
        "UTC0",
        "--setenv",
        "HOME",
        "/tmp",
        "--setenv",
        "LONG",
        long_name,
        "--setenv",
        "ASAN_OPTIONS",
        "detect_leaks=0:exitcode=99",
        "--setenv",
        "UBSAN_OPTIONS",
        "print_stacktrace=1:halt_on_error=1:exitcode=99",
        "--setenv",
        "PATH",
        path,
    ]
    if box:
        cmd += ["--ro-bind", str(links), "/tmp/boxlinks"]
        cmd[cmd.index("/box")] = "/tmp/boxlinks"
    # the pieces of a line run one by one, so that a difference can be located
    cmd += [
        "/usr/bin/bash",
        "-c",
        "/usr/bin/cp -a /tmp/fixture/. /tmp/w/ && cd /tmp/w && umask 022 && " + "{ " + script + "\n}",
    ]
    for limit in (
        15,
        60,
    ):  # a busy computer may need a second try, which is said below: a tool could also hang now and then
        try:
            r = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, timeout=limit)
            return r.stdout, r.stderr, r.returncode
        except subprocess.TimeoutExpired as e:
            print(f"not finished after {limit} s, {'own' if box else 'GNU'} tools: {script[:150]!r}")
            out = e.stdout or b""
    return out, b"TIMEOUT", -1


def split_case(line):
    """Splits a line at top level semicolons outside of quotes, so that the first difference can be shown with its command."""
    out, cur, q, depth, i = [], "", None, 0, 0
    while i < len(line):
        c = line[i]
        if q:
            cur += c
            if c == "\\" and q == '"':
                i += 1
                cur += line[i] if i < len(line) else ""
            elif c == q:
                q = None
        elif c == "\\":
            cur += line[i : i + 2]
            i += 1
        elif c in "'\"":
            q = c
            cur += c
        elif c == "(":
            depth += 1
            cur += c
        elif c == ")":
            depth -= 1
            cur += c
        elif c == ";" and not depth:
            out.append(cur.strip())
            cur = ""
        else:
            cur += c
        i += 1
    if cur.strip():
        out.append(cur.strip())
    return [c for c in out if c]


def joined_lines(text):
    """Cases are lines, but a line with an open quote or a here document continues on the next one."""
    out, cur = [], ""
    for l in text.strip("\n").split("\n"):
        if not cur and (not l.strip() or l.startswith("# ----")):
            continue
        cur += ("\n" if cur else "") + l
        q, i, here = None, 0, None
        while i < len(cur):
            c = cur[i]
            if q:
                if c == "\\" and q == '"':
                    i += 1
                elif c == q:
                    q = None
            elif c == "\\":
                i += 1
            elif c in "'\"":
                q = c
            elif cur.startswith("<<X", i):
                here = "\nX"
                i += 2
            i += 1
        if q or (here and not cur.endswith(here)):
            continue
        out.append(cur)
        cur = ""
    if cur:
        out.append(cur)
    return out


def main():
    verbose = "-v" in sys.argv
    want = [a for a in sys.argv[1:] if a != "-v"]
    cases = [c for c in joined_lines(CASES) if not want or any(w in c for w in want)]
    only = [c for c in BOX_ONLY if not want or any(w in c[0] for w in want)]
    if not BOX.exists():
        sys.exit("build/host/box is missing: make build/host/box")
    with tempfile.TemporaryDirectory(prefix="vectra-tools-") as t:
        t = pathlib.Path(t)
        fx = t / "fixture"
        fx.mkdir()
        long_name = make_fixture(fx)
        links = t / "links"
        links.mkdir()
        (links / "box").symlink_to(BOX)
        for n in subprocess.run([BOX, "--list"], capture_output=True, text=True, check=True).stdout.split():
            (links / n).symlink_to(BOX)
        for n in ("bash", "xz", "zstd"):
            (links / n).symlink_to("/usr/bin/" + n)
        (links / "sh").symlink_to("/usr/bin/bash")
        (links / "cksum").symlink_to("/usr/bin/cksum")

        # a line is state (files change along the way), so every piece prints a marker before its output
        def prepare(c):
            parts = split_case(c)
            body = ""
            for i, p in enumerate(parts):
                body += f"_s=$?; echo '@@{i}@@'; echo '@@{i}@@' >&2; (exit $_s); {p}\n"
            return parts, body

        jobs = {}
        bad = checks = 0
        with concurrent.futures.ThreadPoolExecutor(max(4, (os.cpu_count() or 4) - 2)) as ex:
            for c in cases:
                parts, body = prepare(c)
                jobs[c] = (
                    parts,
                    ex.submit(run, body, False, fx, links, long_name),
                    ex.submit(run, body, True, fx, links, long_name),
                )
            solo = [(s, e, ex.submit(run, s, True, fx, links, long_name)) for s, e in only]
            for c, (parts, ref, got) in jobs.items():
                (ro, re_, rs), (go, ge, gs) = ref.result(), got.result()
                cut = lambda b: {
                    int(x.split(b"@@", 1)[0]): x.split(b"\n", 1)[1] if b"\n" in x else b""
                    for x in (b"\n" + b).split(b"\n@@")[1:]
                    if x[:1].isdigit() and b"@@" in x
                }
                R, G, E, RE = cut(ro), cut(go), cut(ge), cut(re_)
                for i, p in enumerate(parts):
                    checks += 1
                    r, g, e, x = R.get(i), G.get(i), E.get(i, b""), RE.get(i, b"")
                    san = b"Sanitizer" in e or b"runtime error" in e
                    quiet = (
                        bool(e.strip()) != bool(x.strip())
                        and not san
                        and b"obsolescent" not in x
                        and b"Killed" not in x
                    )
                    if r == g and not san and not quiet:
                        continue
                    bad += 1
                    print(f"\n--- {p}" + (f"      after: {parts[i - 1]}" if "$?" in p and i else ""))
                    if r != g:
                        print("expected:", (r or b"(nothing)")[:700].decode(errors="replace"))
                        print("got:     ", (g or b"(nothing)")[:700].decode(errors="replace"))
                    if e.strip() and (san or r != g or quiet):
                        print("messages:", e[: 1500 if san else 400].decode(errors="replace"))
                    elif quiet:
                        print("a message was expected:", x[:300].decode(errors="replace"))
            for s, e, f in solo:
                checks += 1
                o, err, st = f.result()
                san = b"Sanitizer" in err or b"runtime error" in err
                if san or (e is not None and o.decode(errors="replace") != e) or (e is None and (st or err)):
                    bad += 1
                    print(
                        f"\n--- {s}\nexpected: {e}\ngot:      {o.decode(errors='replace')[:700]}\nmessages: {err.decode(errors='replace')[:1500]}"
                    )
                elif verbose:
                    print(f"{s}\n{o.decode(errors='replace')}")
        print(f"\n{checks - bad} of {checks} checks agree")
        sys.exit(bool(bad))


main()
