# SPDX-License-Identifier: GPL-3.0-or-later
# Forge, the code editor.
E = "editor"


def edit(name, start, script, want, ext="c", **k):
    case("forge: " + name, E, ["~/a." + ext], script + "\nkey ctrl+s", {"a." + ext: start}, {"a." + ext: want}, **k)


edit("type and save", "", "type hello\nkey enter\ntype world", "hello\nworld", "txt")
edit(
    "brackets and indentation",
    "",
    "type int main() {\nkey enter\ntype return 0\\;\nkey down\nkey end\nkey enter",
    "int main() {\n    return 0;\n}\n",
)
edit("type over the closing bracket", "", "type f(a)[1]", "f(a)[1]")
edit(
    "python indentation",
    "",
    "type def f():\nkey enter\ntype return [1]\nkey enter\nkey backspace\ntype f()",
    "def f():\n    return [1]\nf()",
    "py",
)
edit("quotes", "", "type x = \"a\"\nkey enter\ntype y = ''\nkey backspace\nkey backspace", 'x = "a"\ny = ', "py")
edit(
    "undo and redo",
    "abc",
    "key end\ntype def\nkey enter\ntype ghi\nkey ctrl+z\nkey ctrl+z\nkey ctrl+z\nkey ctrl+y",
    "abcdef",
    "txt",
)
edit("selection is replaced", "one two three", "key ctrl+right\nkey ctrl+shift+right\ntype X", "one Xthree", "txt")
edit("select all and cut and paste twice", "ab\n", "key ctrl+a\nkey ctrl+x\nkey ctrl+v\nkey ctrl+v", "ab\nab\n", "txt")
edit("copy a line without selection", "one\ntwo", "key ctrl+c\nkey down\nkey home\nkey ctrl+v", "one\none\ntwo", "txt")
edit(
    "three cursors with Ctrl+D",
    "foo bar foo\nfoo",
    "key ctrl+d\nkey ctrl+d\nkey ctrl+d\ntype x1",
    "x1 bar x1\nx1",
    "txt",
)
edit("cursors above and below", "a\nb\nc", "key end\nkey ctrl+alt+down\nkey ctrl+alt+down\ntype !", "a!\nb!\nc!", "txt")
edit("comment on", "int a;\n    int b;\n", "key ctrl+a\nkey ctrl+/", "// int a;\n//     int b;\n")
edit("comment off", "# a\n  # b\n", "key ctrl+a\nkey ctrl+/", "a\n  b\n", "py")
edit("comment in HTML", "<p>x</p>", "key ctrl+/", "<!-- <p>x</p> -->", "html")
edit("duplicate and delete lines", "a\nb\nc", "key ctrl+shift+d\nkey down\nkey ctrl+shift+k", "a\na\nc", "txt")
edit("move lines", "a\nb\nc", "key alt+down\nkey alt+down\nkey alt+up", "b\na\nc", "txt")
edit("indent and outdent", "a\nb\n", "key ctrl+a\nkey tab\nkey tab\nkey shift+tab", "    a\n    b\n", "txt")
edit("tabs in a Makefile", "all:\n", "key ctrl+end\nkey tab\ntype echo", "all:\n\techo", "mk")
edit("Windows line ends stay", "a\r\nb\r\n", "key end\ntype 1\nkey enter\ntype 2", "a1\r\n2\r\nb\r\n", "txt")
edit("other alphabets", "привет", "key end\nkey backspace\nkey shift+left\ntype Ü€", "привÜ€", "txt")
edit("replace all", "aXbXc\nX", "key ctrl+h\ntype X\nkey tab\ntype --\nclick 942 134", "a--b--c\n--", "txt")
edit("find and type over", "one two one", "key ctrl+f\ntype two\nkey enter\nkey esc\ntype 2", "one 2 one", "txt")
edit(
    "suggestion with Tab",
    "counter = 1\n",
    "key ctrl+end\ntype cou\nkey tab\ntype += 1",
    "counter = 1\ncounter+= 1",
    "py",
)
edit("go to a line", "1\n2\n3\n4", "key ctrl+g\ntype 3\nkey enter\nkey end\ntype x", "1\n2\n3x\n4", "txt")
edit("command palette", "b\na\nc", "key ctrl+shift+p\ntype sort\nkey enter", "a\nb\nc", "txt")
edit("mouse selection", "hello world\nabc", "drag 97 110 246 132\ntype X", "X", "txt")
case(
    "forge: new file is saved under a name",
    E,
    [],
    "key ctrl+n\ntype x = 5\nkey ctrl+s\nwait 0.1\nkey ctrl+a\ntype n.py\nkey enter\nwait 0.1",
    {},
    {"Code/n.py": "x = 5"},
)
case("forge: not saved, not written", E, ["~/a.txt"], "type changed", {"a.txt": "old"}, {"a.txt": "old"})
case(
    "forge: rename in the project",
    E,
    ["~/p", "~/p/one.c"],
    "right 140 168\nkey down\nkey down\nkey down\nkey enter\nkey ctrl+a\ntype two.c\nkey enter\nwait 0.1\nclick 500 300\nkey ctrl+end\ntype //x\nkey ctrl+s",
    {"p/one.c": "int a;\n"},
    {"p/two.c": "int a;\n//x", "p/one.c": None},
)
case(
    "forge: new folder and file",
    E,
    ["~/p"],
    "click 235 61\ntype src\nkey enter\nwait 0.1\nclick 207 61\ntype m.py\nkey enter\nwait 0.2\ntype a = 1\nkey ctrl+s\nwait 0.1",
    {"p/x.txt": ""},
    {"p/m.py": "a = 1"},
    check=lambda h, o: None if (h / "p/src").is_dir() else "no folder",
)
case(
    "forge: find in all files",
    E,
    ["~/p"],
    "key ctrl+shift+f\ntype needle\nkey enter\nwait 0.4\nclick 120 179\nwait 0.1\ntype N\nkey ctrl+s",
    {"p/a.c": "x\nint needle;\n", "p/b.txt": "none"},
    {"p/a.c": "x\nint N;\n"},
)
case(
    "forge: runs a C program",
    E,
    ["~/h.c"],
    "key f5\nwait 2",
    {
        "h.c": '#include <stdio.h>\nint main(void) { FILE *f = fopen("out.txt", "w"); fputs("ran", f); fclose(f); return 0; }\n'
    },
    {"out.txt": "ran"},
)
case(
    "forge: runs a text that has no file yet",
    E,
    ["--new=python"],
    "key ctrl+a\ntype open('~/r', 'w').write('yes')\nkey f5\nwait 1.5",
    {},
    {"r": "yes"},
)
case(
    "forge: warns before a full language on a small computer",
    E,
    ["~/h.py"],
    "key f5\nwait 0.5\nkey esc\nwait 0.3",
    {"h.py": "open('r', 'w').write('1')\n"},
    {"r": None},
    env={"FORGE_MEM": "512"},
)
case(
    "forge: runs the full language after the warning",
    E,
    ["~/h.py"],
    "key f5\nwait 0.3\nkey enter\nwait 1.5",
    {"h.py": "open('r', 'w').write('1')\n"},
    {"r": "1"},
    env={"FORGE_MEM": "512"},
)
case(
    "forge: goes to the line of an error",
    E,
    ["~/h.py"],
    "key f5\nwait 1.5\nkey ctrl+j\ntype ok = 1 #\nkey ctrl+s",
    {"h.py": "a = 1\nb = 2\nprint(nope)\n"},
    {"h.py": "a = 1\nb = 2\nok = 1 #print(nope)\n"},
)
case(
    "forge: a file changed by another program is loaded again",
    E,
    ["~/a.txt", "~/b.sh"],
    "key f5\nwait 1\nkey ctrl+j\nkey ctrl+shift+tab\nwait 0.1\nkey ctrl+end\ntype !\nkey ctrl+s",
    {"a.txt": "old", "b.sh": "echo new > a.txt\n"},
    {"a.txt": lambda t: None if t in (b"new\n!", b"old!") else repr(t)},
)
case("forge: binary files are refused", E, ["~/x.bin"], "wait 0.1", {"x.bin": b"a\0b"}, {"x.bin": b"a\0b"})

# the window of an IDE: menus, outline, problems, two files side by side, the small map
CPP = """namespace shop {
template <typename T> class Box : public Base {
public:
    Box(int a) : a_(a) {}
    int size() const { return a_; }
};
int Box::big(int x) {
    // TODO: check the size
    return x;
}
}
static struct point origin(void) {
    return (struct point){ 0, 0 };
}
int only_declared(int a,
                  int b);
"""


def outline(name, ext, text, want):
    """what `forge --outline` prints: kind and name of every line"""

    def check(home, out):
        got = [" ".join(l.split()[1:]) for l in out.splitlines() if l[:6].strip().isdigit()]
        return None if got == want else f"{got}"

    case(f"forge: outline of {name}", E, ["--outline", f"~/o.{ext}"], "", {f"o.{ext}": text}, {}, check=check)


outline(
    "C++",
    "cpp",
    CPP,
    [
        "section shop",
        "type Box",
        "function Box",
        "function size",
        "function Box::big",
        "to do TODO: check the size",
        "function origin",
    ],
)
outline(
    "Python",
    "py",
    "import a\nclass A(B):\n    def f(self):\n        return 'def x'\n\nasync def g():\n    pass\n# FIXME later\n",
    ["type A", "function f", "function g", "to do FIXME later"],
)
outline(
    "JavaScript",
    "js",
    "class A extends B {\n  go(x) {\n    if (x) { y(); }\n  }\n}\nconst f = (a) => a;\nfoo(function () {});\n",
    ["type A", "function go", "function f"],
)
outline(
    "Java",
    "java",
    "public class M {\n  public M(int a) {\n    this.x = f(a);\n  }\n  static <T> List<T> all(int a,\n    int b) throws E {\n  }\n}\n",
    ["type M", "function M", "function all"],
)
outline(
    "Rust",
    "rs",
    "impl fmt::Display for Shop {\n    fn fmt(&self) -> R { }\n}\npub enum K { A }\n",
    ["type fmt::Display for Shop", "function fmt", "type K"],
)
outline("Go", "go", "type S struct {\n}\nfunc (s *S) Add(n int) {\n}\n", ["type S", "function Add"])
outline(
    "Markdown",
    "md",
    "# One\ntext\n## Two\n```\n# no\n```\n### Three\n",
    ["heading One", "heading Two", "heading Three"],
)
outline("a Makefile", "mk", "A := 1\nall: b\n\tcc\n.PHONY: all\nb c:\n", ["function all", "function b c"])
outline(
    "SQL", "sql", "create table if not exists t (a);\nselect 1;\nCREATE VIEW v AS select 2;\n", ["type t", "type v"]
)
outline("JSON and settings", "json", '{\n  "a": 1,\n  "b": {\n    "c": 2\n  }\n}\n', ["key a", "key b", "key c"])
case(
    "forge: menu bar",
    E,
    ["~/a.txt"],
    "click @Selection\nwait 0.1\nclick @Sort the lines\nwait 0.1\nclick @Edit\nwait 0.1\nclick @Undo\nwait 0.1\nclick @Edit\nwait 0.1\nclick @Redo\nwait 0.1\nclick @File\nwait 0.1\nclick @Save",
    {"a.txt": "b\na\nc"},
    {"a.txt": "a\nb\nc"},
)
case(
    "forge: goes to a function by name",
    E,
    ["~/a.cpp"],
    "key ctrl+t\ntype big\nwait 0.1\nkey enter\nwait 0.1\nkey home\ntype //\nkey ctrl+s",
    {"a.cpp": CPP},
    {"a.cpp": CPP.replace("int Box::big", "//int Box::big")},
)
case(
    "forge: click in the outline",
    E,
    ["~/a.cpp"],
    "key ctrl+shift+t\nwait 0.2\nclick 150 140\nwait 0.1\nkey home\ntype //\nkey ctrl+s",
    {"a.cpp": CPP},
    {
        "a.cpp": CPP.replace("    Box(int a)", "    //Box(int a)").replace(
            "//Box(int a) : a_(a) {}", "//Box(int a) : a_(a) {}"
        )
    },
)
case(
    "forge: F8 and the list of problems",
    E,
    ["~/h.py"],
    "key f5\nwait 1.5\nkey ctrl+j\nkey ctrl+home\nkey f8\nkey home\ntype ok = 1 #\nkey ctrl+home\nkey ctrl+shift+m\nwait 0.1\nclick 400 462\nwait 0.1\nkey end\ntype !\nkey ctrl+s",
    {"h.py": "a = 1\nb = 2\nprint(nope)\n"},
    {"h.py": "a = 1\nb = 2\nok = 1 #print(nope)!\n"},
)
case(
    "forge: two files side by side",
    E,
    ["~/a.txt", "~/b.txt"],
    "key ctrl+\\\nwait 0.1\nclick 300 300\nkey ctrl+end\ntype 1\nclick 850 300\nwait 0.1\nkey ctrl+end\ntype 2\nkey ctrl+s\nclick 300 300\nwait 0.1\nkey ctrl+s",
    {"a.txt": "a", "b.txt": "b"},
    check=lambda h, o: (
        None
        if sorted([(h / "a.txt").read_text(), (h / "b.txt").read_text()]) in (["a1", "b2"], ["a2", "b1"])
        else (h / "a.txt").read_text() + "|" + (h / "b.txt").read_text()
    ),
)
case(
    "forge: small map of the file",
    E,
    ["~/a.txt"],
    "click 940 590\nwait 0.3\nclick 400 300\nkey home\ntype X\nkey ctrl+s",
    {"a.txt": "\n".join(f"line {i}" for i in range(900))},
    {
        "a.txt": lambda t: (
            None
            if b"X" in t and int(t.split(b"Xline ")[1].split()[0]) > 700
            else repr(t[t.find(b"X") : t.find(b"X") + 20])
        )
    },
)
case(
    "forge: a target of the Makefile",
    E,
    ["~/p", "~/p/a.txt"],
    "click 23 200\nwait 0.2\nclick @hello\nwait 1",
    {"p/Makefile": "all:\n\ttouch wrong\nhello:\n\techo yes > done.txt\n", "p/a.txt": ""},
    {"p/done.txt": "yes\n", "p/wrong": None},
)
