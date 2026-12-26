// SPDX-License-Identifier: GPL-3.0-or-later
// The languages Forge knows: how they look (one tokenizer, steered by a table) and how a program in them is started.
#include "edit.h"

#define CWORDS "break case continue default do else for goto if return sizeof switch while"
#define CTYPES \
    "auto bool char const double enum extern float inline int long register restrict short signed static struct typedef union unsigned void volatile size_t ssize_t ptrdiff_t intptr_t uintptr_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t wchar_t FILE va_list time_t"
#define JSWORDS \
    "async await break case catch class const continue debugger default delete do else export extends finally for from function get if import in instanceof let new of return set static super switch this throw try typeof var void while with yield"
#define JSTYPES \
    "Array ArrayBuffer BigInt Boolean Date Error Function Map Math Number Object Promise Proxy Reflect RegExp Set String Symbol Uint8Array WeakMap WeakSet JSON console document window globalThis process module require"
#define SQLWORDS \
    "add all alter and as asc begin between by case cast check collate column commit constraint create cross database default delete desc distinct drop each else end except exists explain foreign from full group having if in index inner insert intersect into is join key left like limit natural not offset on or order outer over partition pragma primary recursive references replace returning right rollback row rows select set table then to transaction trigger union unique update using vacuum values view when where window with"
#define SHWORDS \
    "if then else elif fi for while until do done case esac in function select time break continue return exit local export readonly declare unset shift trap eval exec source set alias"
#define SHCMDS \
    "cd echo printf read test true false pwd ls cp mv rm mkdir rmdir cat grep sed awk find sort uniq head tail cut tr wc chmod chown ln touch tar gzip zip unzip curl wget make git sudo kill ps sleep xargs tee env basename dirname date"

// id, name, extensions, file names, line comment, block comment, keywords, types, constants, flags, full, light, needs,
// first program
const struct lang langs[] = {
    { "text", "Plain text", "txt log", "", NULL, NULL, NULL, "", "", "", 0, NULL, NULL, NULL, "" },
    { "c", "C", "c h", "", "//", "/*", "*/", CWORDS, CTYPES, "NULL true false stdin stdout stderr EOF errno",
        LF_PRE | LF_FUNC, "gcc -std=gnu23 -g -O1 -Wall -Wextra -o %o %f -lm && %o", "tcc -Wall -run %f", "gcc",
        "#include <stdio.h>\n\nint main(void) {\n    printf(\"Hello from C\\n\");\n    return 0;\n}\n" },
    { "cpp", "C++", "cpp cc cxx hpp hh hxx ipp", "", "//", "/*", "*/",
        CWORDS
        " and catch class concept const_cast constexpr consteval co_await co_return co_yield decltype delete dynamic_cast explicit final friend module import mutable namespace new noexcept not operator or override private protected public reinterpret_cast requires static_assert static_cast template this throw try typeid typename using virtual",
        CTYPES
        " string string_view vector map set unordered_map unordered_set array pair tuple optional variant unique_ptr shared_ptr function thread mutex atomic span",
        "NULL true false nullptr std cout cin cerr endl", LF_PRE | LF_FUNC,
        "g++ -std=c++23 -g -O1 -Wall -Wextra -o %o %f && %o", "microcpp %f", "g++",
        "#include <iostream>\n#include <string>\n#include <vector>\n\nint main() {\n    std::vector<std::string> words{\"Hello\", \"from\", \"C++\"};\n    for (const auto &w : words) std::cout << w << ' ';\n    std::cout << '\\n';\n}\n" },
    { "java", "Java", "java", "", "//", "/*", "*/",
        "abstract assert break case catch class continue default do else enum extends final finally for if implements import instanceof interface native new non-sealed package permits private protected public record return sealed static strictfp super switch synchronized this throw throws transient try void volatile while with yield",
        "boolean byte char double float int long short var", "true false null", LF_AT | LF_CAP | LF_FUNC | LF_TRIPLE,
        "java %f", "microjava %f", "java",
        "public class %c {\n    public static void main(String[] args) {\n        System.out.println(\"Hello from Java\");\n    }\n}\n" },
    { "python", "Python", "py pyw pyi", "", "#", NULL, NULL,
        "and as assert async await break case class continue def del elif else except finally for from global if import in is lambda match nonlocal not or pass raise return try while with yield",
        "bool bytearray bytes complex dict float frozenset int list object range set str tuple type Exception ValueError TypeError KeyError IndexError RuntimeError OSError",
        "True False None self cls __name__ __init__ __file__ print len open input enumerate zip map filter sorted reversed sum min max abs any all isinstance super",
        LF_TRIPLE | LF_AT | LF_FUNC | LF_COLON, "python3 %f", "micropython %f", "python3",
        "def greet(name):\n    return f\"Hello from {name}\"\n\n\nprint(greet(\"Python\"))\n" },
    { "js", "JavaScript", "js mjs cjs", "", "//", "/*", "*/", JSWORDS, JSTYPES,
        "true false null undefined NaN Infinity", LF_BACK | LF_FUNC | LF_REGEX | LF_AT, "node %f", "qjs %f", "node",
        "const greet = (name) => `Hello from ${name}`;\n\nconsole.log(greet(\"JavaScript\"));\n" },
    { "ts", "TypeScript", "ts mts cts", "", "//", "/*", "*/",
        JSWORDS
        " abstract as asserts declare enum implements infer interface is keyof namespace override private protected public readonly satisfies type",
        JSTYPES " any bigint boolean never number object string symbol unknown Record Partial Readonly Pick Omit",
        "true false null undefined NaN Infinity", LF_BACK | LF_FUNC | LF_REGEX | LF_AT, "node %f", NULL, "node",
        "function greet(name: string): string {\n    return `Hello from ${name}`;\n}\n\nconsole.log(greet(\"TypeScript\"));\n" },
    { "jsx", "React JSX", "jsx tsx", "", "//", "/*", "*/", JSWORDS " interface type as implements enum",
        JSTYPES " any boolean number string", "true false null undefined", LF_BACK | LF_FUNC | LF_AT, NULL, NULL, NULL,
        "export default function App() {\n    return <h1>Hello</h1>;\n}\n" },
    { "rust", "Rust", "rs", "", "//", "/*", "*/",
        "as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref return static struct super trait type union unsafe use where while",
        "bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize", "true false self None Some Ok Err",
        LF_LIFE | LF_CAP | LF_FUNC | LF_NEST | LF_BANG | LF_MULTI, "rustc -g -o %o %f && %o", "microrust %f", "rustc",
        "fn main() {\n    let words = vec![\"Hello\", \"from\", \"Rust\"];\n    println!(\"{}\", words.join(\" \"));\n}\n" },
    { "go", "Go", "go", "", "//", "/*", "*/",
        "break case chan const continue default defer else fallthrough for func go goto if import interface map package range return select struct switch type var",
        "any bool byte comparable complex128 complex64 error float32 float64 int int16 int32 int64 int8 rune string uint uint16 uint32 uint64 uint8 uintptr",
        "true false nil iota append cap clear close copy delete len make max min new panic print println recover",
        LF_BACK | LF_FUNC | LF_TABS, "go run %f", NULL, "go",
        "package main\n\nimport \"fmt\"\n\nfunc main() {\n\tfmt.Println(\"Hello from Go\")\n}\n" },
    { "cs", "C#", "cs csx", "", "//", "/*", "*/",
        "abstract as async await base break case catch checked class const continue default delegate do else enum event explicit extern finally fixed for foreach get goto if implicit in init interface internal is lock namespace new operator out override params partial private protected public readonly record ref required return sealed set sizeof stackalloc static struct switch this throw try typeof unchecked unsafe using virtual when where while with yield",
        "bool byte char decimal double dynamic float int long nint object sbyte short string uint ulong ushort var void",
        "true false null", LF_PRE | LF_CAP | LF_FUNC | LF_AT, NULL, NULL, NULL,
        "Console.WriteLine(\"Hello from C#\");\n" },
    { "kotlin", "Kotlin", "kt kts", "", "//", "/*", "*/",
        "abstract actual as break by catch class companion const constructor continue crossinline data do dynamic else enum expect external final finally for fun get if import in infix init inline inner interface internal is lateinit noinline object open operator out override package private protected public reified return sealed set super suspend tailrec this throw try typealias val var vararg when where while",
        "Any Boolean Byte Char Double Float Int Long Nothing Short String Unit List Map Set Array",
        "true false null it", LF_AT | LF_CAP | LF_FUNC | LF_TRIPLE | LF_NEST, NULL, NULL, NULL,
        "fun main() {\n    println(\"Hello from Kotlin\")\n}\n" },
    { "swift", "Swift", "swift", "", "//", "/*", "*/",
        "actor as associatedtype async await break case catch class continue convenience default defer deinit do dynamic else enum extension fallthrough fileprivate final for func guard if import in indirect init inout internal is lazy let mutating nonisolated open operator override private protocol public repeat required rethrows return some static struct subscript super switch throw throws try typealias unowned var weak where while", "Any Bool Character Double Float Int Int8 Int16 Int32 Int64 String UInt UInt8 Void Array Dictionary Set Optional",
        "true false nil self Self", LF_AT | LF_CAP | LF_FUNC | LF_TRIPLE | LF_NEST | LF_NOSQ, NULL, NULL, NULL,
        "print(\"Hello from Swift\")\n" },
    { "php", "PHP", "php phtml", "", "// #", "/*", "*/",
        "abstract and array as break callable case catch class clone const continue declare default do echo else elseif empty enddeclare endfor endforeach endif endswitch endwhile enum exit extends final finally fn for foreach function global goto if implements include include_once instanceof insteadof interface isset list match namespace new or print private protected public readonly require require_once return static switch throw trait try unset use var while xor yield",
        "bool float int iterable mixed never object string void", "true false null TRUE FALSE NULL PHP_EOL PHP_VERSION",
        LF_DOLLAR | LF_FUNC | LF_CAP | LF_TAGS | LF_MULTI, "php %f", NULL, "php",
        "<?php\nfunction greet(string $name): string {\n    return \"Hello from $name\";\n}\n\necho greet(\"PHP\"), PHP_EOL;\n" },
    { "ruby", "Ruby", "rb rake gemspec ru", "Gemfile Rakefile", "#", NULL, NULL,
        "BEGIN END alias and begin break case class def defined? do else elsif end ensure for if in module next not or redo rescue retry return self super then undef unless until when while yield attr_accessor attr_reader attr_writer include extend private protected public raise require require_relative lambda proc",
        "", "true false nil puts print p gets", LF_CAP | LF_AT | LF_REGEX | LF_MULTI, "ruby %f", NULL, "ruby",
        "def greet(name)\n  \"Hello from #{name}\"\nend\n\nputs greet(\"Ruby\")\n" },
    { "perl", "Perl", "pl pm t", "", "#", NULL, NULL,
        "and bless die do each else elsif eval exists for foreach given if keys last local my next no not or our package print printf push pop redo ref require return say scalar shift sort splice split sprintf sub undef unless unshift until use values wantarray warn when while join map grep open close chomp",
        "", "STDIN STDOUT STDERR", LF_DOLLAR | LF_MULTI, "perl %f", NULL, "perl",
        "use strict;\nuse warnings;\n\nmy @words = (\"Hello\", \"from\", \"Perl\");\nprint join(\" \", @words), \"\\n\";\n" },
    { "lua", "Lua", "lua", "", "--", "--[[", "]]",
        "and break do else elseif end for function global goto if in local not or repeat return then until while",
        "string table math io os coroutine utf8 debug package",
        "true false nil self print pairs ipairs require type tostring tonumber error pcall select setmetatable getmetatable _G",
        LF_LONG | LF_FUNC, "lua %f", "lua %f", "lua",
        "local function greet(name)\n    return \"Hello from \" .. name\nend\n\nprint(greet(\"Lua\"))\n" },
    { "shell", "Shell script", "sh bash zsh ksh profile", ".profile .bashrc .zshrc PKGBUILD APKBUILD", "#", NULL, NULL,
        SHWORDS, SHCMDS, "true false", LF_DOLLAR | LF_WORDHASH | LF_RAWSQ | LF_MULTI | LF_BACK, "sh %f", "sh %f", "sh",
        "#!/bin/sh\n\nname=\"the shell\"\necho \"Hello from $name\"\n" },
    { "html", "HTML", "html htm xhtml vue svelte", "", NULL, "<!--", "-->", "", "", "", LF_TAGS, "browser %f",
        "browser %f", "browser",
        "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n    <meta charset=\"utf-8\">\n    <title>Hello</title>\n    <style>\n        body { font-family: sans-serif; margin: 3em; }\n    </style>\n</head>\n<body>\n    <h1>Hello</h1>\n    <p>This is my page.</p>\n</body>\n</html>\n" },
    { "css", "CSS", "css scss less sass", "", NULL, "/*", "*/", "important from to and not only screen print", "",
        "auto none block inline flex grid absolute relative fixed sticky solid dashed bold normal italic center left right top bottom hidden visible inherit initial transparent white black red green blue pointer",
        LF_CSS | LF_AT, NULL, NULL, NULL, "body {\n    margin: 0;\n    color: #223;\n}\n" },
    { "xml", "XML", "xml svg xsl xsd plist rss atom xaml ui csproj", "", NULL, "<!--", "-->", "", "", "", LF_TAGS, NULL,
        NULL, NULL, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<root>\n</root>\n" },
    { "json", "JSON", "json jsonc json5 webmanifest geojson ipynb", "", "//", "/*", "*/", "", "", "true false null",
        LF_KEYS, NULL, NULL, NULL, "{\n    \"name\": \"example\"\n}\n" },
    { "yaml", "YAML", "yml yaml", "", "#", NULL, NULL, "", "", "true false null yes no on off",
        LF_KEYS | LF_RAWSQ | LF_WORDHASH, NULL, NULL, NULL, "name: example\n" },
    { "toml", "TOML", "toml lock", "", "#", NULL, NULL, "", "", "true false", LF_KEYS | LF_TRIPLE | LF_RAWSQ, NULL,
        NULL, NULL, "name = \"example\"\n" },
    { "ini", "Settings file", "ini conf cfg desktop service properties env editorconfig gitconfig",
        ".gitconfig .editorconfig .env", "# ;", NULL, NULL, "", "", "true false yes no on off", LF_KEYS | LF_WORDHASH,
        NULL, NULL, NULL, "[section]\nkey = value\n" },
    { "md", "Markdown", "md markdown mkd", "README", NULL, "<!--", "-->", "", "", "", LF_MD, NULL, NULL, NULL,
        "# Title\n\nSome *text* with `code`.\n" },
    { "sql", "SQL", "sql", "", "--", "/*", "*/", SQLWORDS,
        "bigint blob boolean char date datetime decimal double float int integer json numeric real serial smallint text time timestamp uuid varchar",
        "null true false count sum avg min max coalesce length lower upper substr round abs now current_timestamp",
        LF_NOCASE | LF_RAWSQ | LF_MULTI, "sqlite3 -box :memory: < %f", NULL, "sqlite3",
        "CREATE TABLE people (name TEXT, born INT);\nINSERT INTO people VALUES ('Ada', 1815), ('Alan', 1912);\nSELECT name, 2026 - born AS years FROM people ORDER BY born;\n" },
    { "make", "Makefile", "mk mak", "Makefile makefile GNUmakefile", "#", NULL, NULL,
        "define endef export ifdef ifeq ifndef ifneq else endif include override private unexport vpath", "",
        "shell wildcard patsubst subst foreach filter sort dir notdir basename addprefix addsuffix call eval",
        LF_DOLLAR | LF_WORDHASH | LF_KEYS | LF_NOSQ | LF_TABS, "make -C %d", NULL, "make",
        "all:\n\techo \"Hello from make\"\n" },
    { "cmake", "CMake", "cmake", "CMakeLists.txt", "#", NULL, NULL,
        "if else elseif endif foreach endforeach while endwhile function endfunction macro endmacro return include find_package project cmake_minimum_required add_executable add_library add_subdirectory add_custom_command add_custom_target target_link_libraries target_include_directories target_compile_options target_sources set unset option message install list string file",
        "PUBLIC PRIVATE INTERFACE REQUIRED VERSION STATIC SHARED", "ON OFF TRUE FALSE", LF_DOLLAR | LF_NOCASE | LF_NOSQ,
        NULL, NULL, NULL, "" },
    { "docker", "Dockerfile", "dockerfile", "Dockerfile Containerfile", "#", NULL, NULL,
        "FROM RUN CMD LABEL EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG ONBUILD STOPSIGNAL HEALTHCHECK SHELL AS",
        "",
        "", LF_DOLLAR | LF_WORDHASH | LF_RAWSQ, NULL, NULL, NULL, "" },
    { "asm", "Assembly", "s asm S inc nasm", "", "# ; //", "/*", "*/",
        "mov movl movq movb movzx movsx lea add sub mul imul div idiv inc dec neg and or xor not shl shr sar rol ror push pop call ret jmp je jne jz jnz jg jge jl jle ja jae jb jbe jc jnc js jns loop cmp test int syscall sysret iretq hlt nop cli sti cpuid rdmsr wrmsr rep movsb movsq stosb stosq cmove cmovne sete setne leave enter", "rax rbx rcx rdx rsi rdi rbp rsp r8 r9 r10 r11 r12 r13 r14 r15 eax ebx ecx edx esi edi ebp esp ax bx cx dx al bl cl dl ah bh ch dh xmm0 xmm1 xmm2 xmm3 xmm4 xmm5 xmm6 xmm7 cr0 cr3 cr4 byte word dword qword ptr",
        "section segment global extern bits org equ db dw dd dq resb resw resd resq",
        LF_AT | LF_NOCASE | LF_DOLLAR | LF_KEYS, "gcc -nostdlib -static -g -o %o %f && %o", NULL, "gcc",
        ".globl _start\n.text\n_start:\n    mov $1, %eax            # write(1, text, length)\n    mov $1, %edi\n    lea text(%rip), %rsi\n    mov $length, %edx\n    syscall\n    mov $60, %eax           # exit(0)\n    xor %edi, %edi\n    syscall\n\n.section .rodata\ntext:\n    .ascii \"Hello from assembly\\n\"\n    length = . - text\n" },
    { "zig", "Zig", "zig zon", "", "//", NULL, NULL,
        "align and asm break catch comptime const continue defer else enum errdefer error export extern fn for if inline noalias opaque or orelse packed pub resume return struct suspend switch test threadlocal try union unreachable usingnamespace var volatile while",
        "anyerror anyopaque anytype bool comptime_int f32 f64 i16 i32 i64 i8 isize noreturn type u16 u32 u64 u8 usize void",
        "true false null undefined", LF_AT | LF_CAP | LF_FUNC, NULL, NULL, NULL, "" },
    { "dart", "Dart", "dart", "", "//", "/*", "*/",
        "abstract as assert async await base break case catch class const continue covariant default deferred do else enum export extends extension external factory final finally for get hide if implements import in interface is late library mixin new on operator part required rethrow return sealed set show static super switch sync this throw try typedef var when while with yield",
        "bool double dynamic int num void String List Map Set Object Future Stream", "true false null",
        LF_AT | LF_CAP | LF_FUNC | LF_TRIPLE, NULL, NULL, NULL, "" },
    { "scala", "Scala", "scala sc sbt", "", "//", "/*", "*/",
        "abstract case catch class def do else enum export extends final finally for given if implicit import lazy match new object override package private protected return sealed super then this throw trait try type using val var while with yield",
        "Any Boolean Byte Char Double Float Int Long Nothing Short String Unit", "true false null",
        LF_AT | LF_CAP | LF_FUNC | LF_TRIPLE | LF_NEST, NULL, NULL, NULL, "" },
    { "groovy", "Groovy", "groovy gradle", "Jenkinsfile", "//", "/*", "*/",
        "abstract as assert break case catch class continue def default do else enum extends final finally for if implements import in instanceof interface new package private protected public return static super switch this throw throws trait try void while",
        "boolean byte char double float int long short String", "true false null it",
        LF_AT | LF_CAP | LF_FUNC | LF_TRIPLE, NULL, NULL, NULL, "" },
    { "r", "R", "r R rmd", ".Rprofile", "#", NULL, NULL,
        "break else for function if in next repeat return while library require", "",
        "TRUE FALSE NULL NA NaN Inf c list data.frame matrix print paste cat length sum mean", LF_FUNC | LF_MULTI, NULL,
        NULL, NULL, "" },
    { "julia", "Julia", "jl", "", "#", "#=", "=#",
        "abstract baremodule begin break catch const continue do else elseif end export finally for function global if import in let local macro module mutable primitive quote return struct try type using where while",
        "Any Bool Char Float32 Float64 Int Int32 Int64 String Symbol UInt8 Vector Matrix Array Dict Set Tuple Nothing",
        "true false nothing missing pi", LF_TRIPLE | LF_AT | LF_CAP | LF_FUNC | LF_NEST, NULL, NULL, NULL, "" },
    { "haskell", "Haskell", "hs lhs", "", "--", "{-", "-}",
        "case class data default deriving do else family forall foreign if import in infix infixl infixr instance let module newtype of qualified then type where",
        "", "True False Nothing Just Left Right otherwise", LF_CAP | LF_NEST | LF_NOSQ, NULL, NULL, NULL, "" },
    { "ocaml", "OCaml", "ml mli", "", NULL, "(*", "*)",
        "and as assert begin class constraint do done downto else end exception external for fun function functor if in include inherit initializer lazy let match method module mutable new object of open or private rec sig struct then to try type val virtual when while with",
        "array bool bytes char float int list option string unit", "true false None Some", LF_CAP | LF_NEST | LF_NOSQ,
        NULL, NULL, NULL, "" },
    { "fsharp", "F#", "fs fsx fsi", "", "//", "(*", "*)",
        "abstract and as assert base begin class default delegate do done downcast downto elif else end exception extern finally for fun function global if in inherit inline interface internal lazy let match member module mutable namespace new null of open or override private public rec return static struct then to try type upcast use val when while with yield",
        "bool byte char float int list option seq string unit", "true false None Some",
        LF_CAP | LF_NEST | LF_NOSQ | LF_TRIPLE, NULL, NULL, NULL, "" },
    { "elixir", "Elixir", "ex exs", "", "#", NULL, NULL,
        "after and case catch cond def defexception defimpl defmacro defmodule defp defprotocol defstruct do else end fn for if import in not or quote raise receive require rescue try unless unquote use when with",
        "", "true false nil", LF_CAP | LF_AT | LF_TRIPLE, NULL, NULL, NULL, "" },
    { "erlang", "Erlang", "erl hrl", "", "%", NULL, NULL,
        "after and andalso band begin bnot bor bsl bsr bxor case catch cond div end fun if let not of or orelse receive rem try when xor",
        "", "true false ok error undefined", LF_CAP | LF_FUNC, NULL, NULL, NULL, "" },
    { "lisp", "Lisp", "lisp lsp cl el scm ss rkt clj cljs edn", "", ";", "#|", "|#",
        "and begin case catch cond def define define-syntax defmacro defn defun defvar defparameter do else fn if lambda let let* letrec loop ns or progn quote recur require set! setq unless use when while",
        "", "nil t true false #t #f", LF_LISP | LF_NOSQ | LF_NEST | LF_MULTI, NULL, NULL, NULL, "" },
    { "pascal", "Pascal", "pas pp lpr dpr", "", "//", "{", "}", "and array as asm begin case class const constructor destructor div do downto else end except exports file finalization finally for function goto if implementation in inherited initialization inline interface is label library mod nil not object of or packed procedure program property raise record repeat set shl shr then threadvar to try type unit until uses var while with xor",
        "boolean byte cardinal char double extended int64 integer longint real shortint single smallint string word",
        "true false writeln write readln", LF_NOCASE | LF_RAWSQ | LF_FUNC, NULL, NULL, NULL, "" },
    { "fortran", "Fortran", "f f90 f95 f03 f08 for", "", "!", NULL, NULL,
        "allocatable allocate associate call case contains cycle deallocate do else elseif end enddo endif exit function goto if implicit in inout intent interface kind module none only out parameter pointer print procedure program public private read result return select stop subroutine then type use where while write",
        "character complex integer logical real double precision", "true false", LF_NOCASE | LF_FUNC | LF_RAWSQ, NULL,
        NULL, NULL, "" },
    { "basic", "Basic", "bas vb vbs", "", "'", NULL, NULL,
        "and as byref byval call case class const declare dim do each else elseif end exit for function get gosub goto if implements imports in input is let loop me mod module new next not nothing of on option or print private property public redim rem return select set shared static step stop sub then throw to try until using wend while with xor",
        "boolean byte char date decimal double integer long object short single string variant", "true false",
        LF_NOCASE | LF_NOSQ, NULL, NULL, NULL, "" },
    { "powershell", "PowerShell", "ps1 psm1 psd1", "", "#", "<#", "#>",
        "begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach function if in param process return switch throw trap try until using while",
        "", "", LF_DOLLAR | LF_NOCASE | LF_RAWSQ | LF_MULTI, NULL, NULL, NULL, "" },
    { "batch", "Batch file", "bat cmd", "", "rem ::", NULL, NULL,
        "call cd cls copy del dir do echo else endlocal exit for goto if in md mkdir move not pause popd pushd rd ren rmdir set setlocal shift start title type exist errorlevel",
        "", "", LF_NOCASE | LF_NOSQ, NULL, NULL, NULL, "" },
    { "glsl", "Shader", "glsl vert frag comp geom hlsl wgsl metal", "", "//", "/*", "*/",
        CWORDS
        " attribute buffer centroid discard flat highp in inout invariant layout lowp mediump out precision smooth uniform varying struct fn let var",
        "bool float int uint void vec2 vec3 vec4 ivec2 ivec3 ivec4 mat2 mat3 mat4 sampler2D samplerCube float2 float3 float4 f32 i32 u32",
        "true false gl_Position gl_FragCoord gl_FragColor", LF_PRE | LF_FUNC | LF_AT, NULL, NULL, NULL, "" },
    { "verilog", "Verilog", "v sv svh vh", "", "//", "/*", "*/",
        "always always_comb always_ff and assign begin buf case casex casez class default defparam else end endcase endclass endfunction endgenerate endinterface endmodule endpackage endtask enum for forever fork function generate genvar if initial inout input interface join localparam logic modport module negedge nor not or output package parameter posedge repeat return struct task typedef unique wait while xor",
        "bit byte int integer real reg shortint signed string time unsigned wire", "", LF_FUNC, NULL, NULL, NULL, "" },
    { "vhdl", "VHDL", "vhd vhdl", "", "--", NULL, NULL,
        "abs access after alias all and architecture array assert attribute begin block body buffer bus case component configuration constant downto else elsif end entity exit file for function generate generic group if impure in inout is label library linkage literal loop map mod nand new next nor not null of on open or others out package port postponed procedure process pure range record register rem report return select severity shared signal sla sll sra srl subtype then to transport type unaffected units until use variable wait when while with xnor xor",
        "bit bit_vector boolean integer natural positive real signed std_logic std_logic_vector string time unsigned",
        "true false", LF_NOCASE, NULL, NULL, NULL, "" },
    { "proto", "Protocol Buffers", "proto", "", "//", "/*", "*/",
        "enum extend extensions import message oneof option optional package public repeated required reserved returns rpc service stream syntax to weak",
        "bool bytes double fixed32 fixed64 float int32 int64 map sint32 sint64 string uint32 uint64", "true false",
        LF_CAP, NULL, NULL, NULL, "" },
    { "graphql", "GraphQL", "graphql gql", "", "#", NULL, NULL,
        "directive enum extend fragment implements input interface mutation on query scalar schema subscription type union",
        "Boolean Float ID Int String", "true false null", LF_CAP | LF_DOLLAR | LF_AT | LF_TRIPLE | LF_KEYS, NULL, NULL,
        NULL, "" },
    { "tex", "LaTeX", "tex sty cls bib", "", "%", NULL, NULL, "", "", "", LF_DOLLAR, NULL, NULL, NULL,
        "\\documentclass{article}\n\\begin{document}\nHello\n\\end{document}\n" },
    { "vim", "Vim script", "vim", ".vimrc", "\"", NULL, NULL,
        "augroup autocmd call command else elseif endfor endfunction endif endwhile execute for function if in let map nmap noremap nnoremap return set syntax while",
        "", "", 0, NULL, NULL, NULL, "" },
    { "awk", "AWK", "awk", "", "#", NULL, NULL,
        "BEGIN END break continue delete do else exit for function getline if in next print printf return while", "",
        "NR NF FS OFS RS ORS FILENAME length substr split gsub sub match sprintf tolower toupper index int",
        LF_DOLLAR | LF_FUNC | LF_NOSQ, NULL, NULL, NULL, "" },
    { "tcl", "Tcl", "tcl tk", "", "#", NULL, NULL,
        "append array break catch continue else elseif eval expr for foreach global if incr info lappend lindex list llength namespace package proc puts return set source string switch unset upvar variable while",
        "", "", LF_DOLLAR | LF_WORDHASH | LF_NOSQ | LF_MULTI, NULL, NULL, NULL, "" },
    { "nix", "Nix", "nix", "", "#", "/*", "*/", "assert else if in inherit let or rec then with import", "",
        "true false null", LF_NOSQ | LF_MULTI, NULL, NULL, NULL, "" },
    { "diff", "Changes", "diff patch rej", "", NULL, NULL, NULL, "", "", "", LF_DIFF, NULL, NULL, NULL, "" },
};

const int nlangs = LEN(langs);

static bool in_list(const char *l, const char *w, int n) {
    for (const char *p = l; *p;) {
        int k = strcspn(p, " ");
        if (k == n && !strncmp(p, w, n)) return true;
        p += k;
        while (*p == ' ') p++;
    }
    return false;
}

const struct lang *lang_by_id(const char *id) {
    for (int i = 0; i < nlangs; i++)
        if (!strcmp(langs[i].id, id)) return &langs[i];
    return &langs[0];
}

const struct lang *lang_for(const char *path, const char *first) {
    const char *b = base_name(path), *e = strrchr(b, '.');
    for (int i = 0; i < nlangs; i++)
        if (*langs[i].files && in_list(langs[i].files, b, strlen(b))) return &langs[i];
    if (e && e[1]) {
        char x[16];
        snprintf(x, sizeof(x), "%s", e + 1);
        for (int i = 0; i < nlangs; i++)
            if (in_list(langs[i].exts, x, strlen(x))) return &langs[i];
        for (char *c = x; *c; c++) *c = tolower((u8)*c);
        for (int i = 0; i < nlangs; i++)
            if (in_list(langs[i].exts, x, strlen(x))) return &langs[i];
    }
    if (first && !strncmp(first, "#!", 2)) {
        static const char *const S[][2] = { { "python", "python" }, { "node", "js" }, { "qjs", "js" },
            { "perl", "perl" }, { "ruby", "ruby" }, { "php", "php" }, { "lua", "lua" }, { "awk", "awk" },
            { "make", "make" }, { "sh", "shell" } };
        for (int i = 0; i < LEN(S); i++)
            if (strstr(first, S[i][0])) return lang_by_id(S[i][1]);
    }
    if (first && !strncmp(first, "<?php", 5)) return lang_by_id("php");
    if (first && !strncmp(first, "<?xml", 5)) return lang_by_id("xml");
    if (first && (!strncasecmp(first, "<!doctype html", 14) || !strncasecmp(first, "<html", 5)))
        return lang_by_id("html");
    return &langs[0];
}

// ---- words: a hash table for every language, made when it is first used -------------------------
struct wtab {
    u16 mask;
    struct {
        const char *s;
        u8 n, k;
    } e[];
};

static u32 whash(const char *s, int n, bool lower) {
    u32 h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (u8)(lower ? tolower((u8)s[i]) : s[i])) * 16777619u;
    return h ^ h >> 15;
}

static int word_kind(const struct lang *L, const char *s, int n) {
    static struct wtab *tab[LEN(langs)];
    int i = L - langs;
    bool nc = L->flags & LF_NOCASE;
    if (n > 40) return 0;
    if (!tab[i]) {
        const char *l[3] = { L->kw, L->ty, L->co };
        int cnt = 1;
        for (int j = 0; j < 3; j++)
            for (const char *p = l[j]; *p; p++) cnt += *p == ' ' || !p[1];
        int size = 16;
        while (size < cnt * 2) size *= 2;
        struct wtab *t = calloc(1, sizeof(*t) + size * sizeof(t->e[0]));
        t->mask = size - 1;
        static const u8 K[3] = { HK_KEYWORD, HK_TYPE, HK_CONST };
        for (int j = 0; j < 3; j++)
            for (const char *p = l[j]; *p;) {
                int k = strcspn(p, " ");
                u32 h = whash(p, k, nc) & t->mask;
                while (t->e[h].s && !(t->e[h].n == k && !strncmp(t->e[h].s, p, k))) h = (h + 1) & t->mask;
                if (!t->e[h].s) {
                    t->e[h].s = p;
                    t->e[h].n = k;
                    t->e[h].k = K[j];
                }
                p += k;
                while (*p == ' ') p++;
            }
        tab[i] = t;
    }
    struct wtab *t = tab[i];
    for (u32 h = whash(s, n, nc) & t->mask; t->e[h].s; h = (h + 1) & t->mask)
        if (t->e[h].n == n && !(nc ? strncasecmp(t->e[h].s, s, n) : strncmp(t->e[h].s, s, n))) return t->e[h].k;
    return 0;
}

// ---- the tokenizer ------------------------------------------------------------------------------
// The state at the start of a line: the low six bits say what is still open, the two high bits which language is
// embedded (HTML and PHP).
enum {
    S_NONE = 0,
    S_COMM = 1 /* .. 15: nested */,
    S_TRI2 = 16,
    S_TRI1,
    S_BACK,
    S_LONG,
    S_DQ,
    S_SQ,
    S_TAG,
    S_FENCE,
    S_RAW,
    S_BODY,
    IN_JS = 0x40,
    IN_CSS = 0x80,
    IN_PHP = 0xC0
};

static bool at(const char *s, int i, int n, const char *w) {
    int k = strlen(w);
    return i + k <= n && !memcmp(s + i, w, k);
}

static bool idc(u8 c) { return isalnum(c) || c == '_' || c >= 128; }

static void paint(u8 *k, int a, int b, int c) {
    if (b > a) memset(k + a, c, b - a);
}

// colours up to the closing quote; returns the position after it, or -1 when the line ends first
static int str_end(const struct lang *L, const char *s, int i, int n, char q, u8 *k, bool raw) {
    while (i < n) {
        if (s[i] == q) {
            k[i] = HK_STRING;
            return i + 1;
        }
        if (s[i] == '\\' && !raw && i + 1 < n) {
            int e = i + 2;
            if (s[i + 1] == 'x')
                while (e < n && e < i + 4 && isxdigit((u8)s[e])) e++;
            else if (s[i + 1] == 'u')
                while (e < n && e < i + 6 && isxdigit((u8)s[e])) e++;
            paint(k, i, e, HK_ESC);
            i = e;
            continue;
        }
        if (((s[i] == '$' && (L->flags & LF_DOLLAR || q == '`')) || (s[i] == '#' && !strcmp(L->id, "ruby"))) && !raw &&
            q != '\'' && i + 1 < n &&
            (s[i + 1] == '{' || (s[i] == '$' && L->flags & LF_DOLLAR && (idc(s[i + 1]) || s[i + 1] == '(')))) {
            int e = i + 1;
            if (s[e] == '{' || s[e] == '(') {
                char o = s[e], c = o == '{' ? '}' : ')';
                int d = 0;
                while (e < n) {
                    d += s[e] == o;
                    d -= s[e] == c;
                    e++;
                    if (!d) break;
                }
            } else
                while (e < n && idc(s[e])) e++;
            paint(k, i, e, HK_VAR);
            i = e;
            continue;
        }
        k[i++] = HK_STRING;
    }
    return -1;
}

static int code(const struct lang *L, const char *s, int a, int n, int st, u8 *k) {
    // prev: the last character that was not a space, for / as a regular expression
    u32 f = L->flags;
    int i = a, first = a;
    while (first < n && isspace((u8)s[first])) first++;
    bool lead = st == 0;
    int prev = 0;
    int bol = L->bo ? strlen(L->bo) : 0, bcl = L->bc ? strlen(L->bc) : 0;
    while (i < n || st) {
        if (st) {
            if (st < 16) {
                int j = i, d = st;
                while (j < n && d) {
                    if (f & LF_NEST && at(s, j, n, L->bo)) {
                        d = MIN(d + 1, 15);
                        j += bol;
                    } else if (at(s, j, n, L->bc)) {
                        d--;
                        j += bcl;
                    } else j++;
                }
                paint(k, i, j, HK_COMMENT);
                i = j;
                st = d;
                if (d) return d;
                continue;
            }
            if (st == S_TRI2 || st == S_TRI1) {
                char q = st == S_TRI2 ? '"' : '\'';
                int j = i;
                while (j < n) {
                    if (s[j] == '\\' && j + 1 < n) {
                        paint(k, j, j + 2, HK_ESC);
                        j += 2;
                        continue;
                    }
                    if (j + 2 < n && s[j] == q && s[j + 1] == q && s[j + 2] == q) {
                        paint(k, j, j + 3, HK_STRING);
                        j += 3;
                        st = 0;
                        break;
                    }
                    k[j++] = HK_STRING;
                }
                i = j;
                if (st) return st;
                prev = '"';
                continue;
            }
            if (st == S_LONG) {
                int j = i;
                while (j < n && !at(s, j, n, "]]")) j++;
                if (j < n) {
                    j += 2;
                    st = 0;
                }
                paint(k, i, j, HK_STRING);
                i = j;
                if (st) return st;
                continue;
            }
            char q = st == S_DQ ? '"' : st == S_SQ ? '\'' : '`';
            int j = str_end(L, s, i, n, q, k, (st == S_SQ && f & LF_RAWSQ) || (st == S_BACK && !strcmp(L->id, "go")));
            if (j < 0) return st;
            i = j;
            st = 0;
            prev = '"';
            continue;
        }
        u8 c = s[i];
        if (c == ' ' || c == '\t') {
            k[i++] = 0;
            continue;
        }
        bool start = i == first && lead;
        if (L->bo && at(s, i, n, L->bo)) {
            paint(k, i, i + bol, HK_COMMENT);
            i += bol;
            st = 1;
            continue;
        }
        if (L->cm) {
            bool hit = false;
            for (const char *p = L->cm; *p && !hit;) {
                int m = strcspn(p, " ");
                if (i + m <= n &&
                    !(f & LF_NOCASE && isalpha((u8)*p) ? strncasecmp(s + i, p, m) : memcmp(s + i, p, m)) &&
                    !(isalpha((u8)*p) && (!start || (i + m < n && idc(s[i + m])))) &&
                    !((f & LF_WORDHASH || !strcmp(L->id, "php")) && *p == '#' && i > a && s[i - 1] != ' ' &&
                        s[i - 1] != '\t' && s[i - 1] != ';') &&
                    !(!strcmp(L->id, "php") && *p == '#' && i + 1 < n && s[i + 1] == '[') &&
                    !(!strcmp(L->id, "vim") && !start) &&
                    !(!strcmp(L->id, "asm") && *p == '#' && i + 1 < n && isdigit((u8)s[i + 1])))
                    hit = true;
                p += m;
                while (*p == ' ') p++;
            }
            if (hit) {
                paint(k, i, n, HK_COMMENT);
                return 0;
            }
        }
        if (c == '#' && f & LF_PRE && start) {
            int j = i + 1;
            while (j < n && s[j] == ' ') j++;
            int w = j;
            while (j < n && idc(s[j])) j++;
            paint(k, i, j, HK_PRE);
            if (at(s, w, n, "include") || at(s, w, n, "import")) {
                int z = j;
                while (z < n && s[z] == ' ') k[z++] = 0;
                if (z < n && s[z] == '<') {
                    int y = z;
                    while (y < n && s[y] != '>') y++;
                    y = MIN(y + 1, n);
                    paint(k, z, y, HK_STRING);
                    j = y;
                }
            }
            i = j;
            prev = 'a';
            continue;
        }
        if (f & LF_TRIPLE && (c == '"' || c == '\'') && i + 2 < n && s[i + 1] == c && s[i + 2] == c) {
            paint(k, i, i + 3, HK_STRING);
            i += 3;
            st = c == '"' ? S_TRI2 : S_TRI1;
            continue;
        }
        if (f & LF_LONG && c == '[' && i + 1 < n && s[i + 1] == '[') {
            k[i] = k[i + 1] = HK_STRING;
            i += 2;
            st = S_LONG;
            continue;
        }
        if (c == '\'' && f & LF_LIFE) {
            if (i + 2 < n && s[i + 1] != '\\' && s[i + 2] != '\'' && !((u8)s[i + 1] >= 128) && idc(s[i + 1])) {
                int j = i + 1;
                while (j < n && idc(s[j])) j++;
                paint(k, i, j, HK_ATTR);
                i = j;
                prev = 'a';
                continue;
            }
        }
        if (c == '\'' && f & LF_LISP) {
            k[i++] = HK_PUNCT;
            continue;
        }
        if (c == '\'' && f & LF_NOSQ && (!strcmp(L->id, "haskell") || !strcmp(L->id, "ocaml")) && i + 2 < n) {
            int e = s[i + 1] == '\\' ? i + 3 : i + 2;
            if (e < n && s[e] == '\'') {
                paint(k, i, e + 1, HK_STRING);
                i = e + 1;
                continue;
            }
        }
        if (c == '"' || (c == '\'' && !(f & LF_NOSQ)) || (c == '`' && f & LF_BACK)) {
            int j = c == '"' && f & LF_KEYS ? i + 1 : 0;
            if (j) {
                while (j < n && s[j] != '"') j += s[j] == '\\' ? 2 : 1;
                int z = MIN(j + 1, n);
                while (z < n && s[z] == ' ') z++;
                if (j < n && z < n && s[z] == ':') {
                    paint(k, i, j + 1, HK_ATTR);
                    i = j + 1;
                    prev = 'a';
                    continue;
                }
            }
            k[i] = HK_STRING;
            j = str_end(L, s, i + 1, n, c, k, (c == '\'' && f & LF_RAWSQ) || (c == '`' && !strcmp(L->id, "go")));
            if (j < 0) {
                if (c == '`' || f & LF_MULTI || (n && s[n - 1] == '\\'))
                    return c == '"' ? S_DQ : c == '`' ? S_BACK : S_SQ;
                return 0;
            }
            i = j;
            prev = '"';
            continue;
        }
        if (c == '/' && f & LF_REGEX && (!prev || strchr("(,=:[!&|?{};~+-*%<>^", prev) || prev == 1)) {
            int j = i + 1;
            bool set = false;
            while (j < n && (s[j] != '/' || set)) {
                if (s[j] == '\\') j++;
                else if (s[j] == '[') set = true;
                else if (s[j] == ']') set = false;
                j++;
            }
            if (j < n && j > i + 1) {
                j++;
                while (j < n && isalpha((u8)s[j])) j++;
                paint(k, i, j, HK_STRING);
                i = j;
                prev = '"';
                continue;
            }
        }
        if (c == '$' && f & LF_DOLLAR) {
            int j = i + 1;
            if (j < n && (s[j] == '{' || s[j] == '(')) {
                char o = s[j], z = o == '{' ? '}' : ')';
                if (o == '(' && strcmp(L->id, "make")) {
                    k[i] = k[j] = HK_VAR;
                    i = j + 1;
                    prev = '(';
                    continue;
                }
                int d = 0;
                while (j < n) {
                    d += s[j] == o;
                    d -= s[j] == z;
                    j++;
                    if (!d) break;
                }
            } else if (j < n && idc(s[j]))
                while (j < n && idc(s[j])) j++;
            else if (j < n && strchr("@#?*$!-<^", s[j])) j++;
            paint(k, i, j, HK_VAR);
            i = j;
            prev = 'a';
            continue;
        }
        if (c == '%' && !strcmp(L->id, "asm")) {
            int j = i + 1;
            while (j < n && idc(s[j])) j++;
            paint(k, i, j, HK_TYPE);
            i = j;
            continue;
        }
        if (c == '%' && !strcmp(L->id, "perl") && i + 1 < n && (isalpha((u8)s[i + 1]) || s[i + 1] == '_') &&
            (!prev || !idc(prev))) {
            int j = i + 1;
            while (j < n && idc(s[j])) j++;
            paint(k, i, j, HK_VAR);
            i = j;
            prev = 'a';
            continue;
        }
        if (c == '\\' && !strcmp(L->id, "tex")) {
            int j = i + 1;
            while (j < n && (isalpha((u8)s[j]) || s[j] == '*')) j++;
            paint(k, i, MAX(j, MIN(i + 2, n)), HK_KEYWORD);
            i = MAX(j, MIN(i + 2, n));
            continue;
        }
        if (c == '@' && (f & LF_AT || !strcmp(L->id, "perl"))) {
            int j = i + 1;
            while (j < n && (idc(s[j]) || s[j] == '.' || (f & LF_CSS && s[j] == '-') || (s[j] == '@' && j == i + 1)))
                j++;
            if (j > i + 1) {
                paint(k, i, j, !strcmp(L->id, "ruby") || !strcmp(L->id, "perl") ? HK_VAR : HK_PRE);
                i = j;
                prev = 'a';
                continue;
            }
        }
        if (f & LF_CSS && c == '#' && i + 1 < n && isxdigit((u8)s[i + 1])) {
            int j = i + 1;
            while (j < n && isxdigit((u8)s[j])) j++;
            if (j == n || !(idc(s[j]) || s[j] == '-')) {
                int z = j;
                while (z < n && s[z] != '{' && s[z] != ';') z++;
                if (z == n || s[z] == ';') {
                    paint(k, i, j, HK_NUMBER);
                    i = j;
                    prev = 'a';
                    continue;
                }
            }
        }
        if (f & LF_CSS && (c == '.' || c == '#') && i + 1 < n &&
            (isalpha((u8)s[i + 1]) || s[i + 1] == '_' || s[i + 1] == '-')) {
            int j = i + 1;
            while (j < n && (idc(s[j]) || s[j] == '-')) j++;
            paint(k, i, j, HK_TYPE);
            i = j;
            prev = 'a';
            continue;
        }
        if (isdigit(c) || (c == '.' && i + 1 < n && isdigit((u8)s[i + 1]) && !idc(prev))) {
            int j = i + 1;
            bool hex = c == '0' && j < n && (s[j] == 'x' || s[j] == 'X' || s[j] == 'b' || s[j] == 'o');
            while (j < n &&
                (isalnum((u8)s[j]) || s[j] == '_' ||
                    (s[j] == '.' && !hex && !(j + 1 < n && (s[j + 1] == '.' || isalpha((u8)s[j + 1])))) ||
                    ((s[j] == '+' || s[j] == '-') && !hex && (s[j - 1] == 'e' || s[j - 1] == 'E')) ||
                    (s[j] == '\'' && !strcmp(L->id, "cpp") && j + 1 < n && isxdigit((u8)s[j + 1]))))
                j++;
            if (f & LF_CSS && j < n && s[j] == '%') j++;
            paint(k, i, j, HK_NUMBER);
            i = j;
            prev = '0';
            continue;
        }
        if (idc(c) || (f & LF_CSS && c == '-') || (f & LF_LISP && strchr("+-*/<>=!?:&", c)) ||
            (c == '.' && start && !strcmp(L->id, "asm"))) {
            int j = i + 1;
            while (j < n &&
                (idc(s[j]) || ((s[j] == '-') && f & (LF_CSS | LF_LISP)) ||
                    (f & LF_LISP && strchr("+*/<>=!?:.", s[j])) ||
                    (s[j] == '?' && !strcmp(L->id, "ruby") && j + 1 < n && s[j + 1] != ' ') ||
                    (c == '.' && s[j] == '.') ||
                    ((s[j] == '-' || s[j] == '.') && f & LF_KEYS && strcmp(L->id, "json") && strcmp(L->id, "asm"))))
                j++;
            int m = j - i, kind = word_kind(L, s + i, m);
            if (j < n && (s[j] == '"' || s[j] == '\'') && m <= 3 && !(f & (LF_NOSQ | LF_DOLLAR)) &&
                ((!strcmp(L->id, "python") && strspn(s + i, "rRbBfFuUtT") >= (size_t)m) ||
                    (!strcmp(L->id, "rust") && strspn(s + i, "brc") >= (size_t)m) ||
                    (!strcmp(L->id, "cpp") && strspn(s + i, "uUL8R") >= (size_t)m) ||
                    (!strcmp(L->id, "c") && strspn(s + i, "uUL8") >= (size_t)m))) {
                paint(k, i, j, HK_STRING);
                i = j;
                continue;
            }
            int z = j;
            while (z < n && (s[z] == ' ' || s[z] == '\t')) z++;
            char nx = z < n ? s[z] : 0;
            if (f & LF_KEYS && (start || (prev == '-' && !strcmp(L->id, "yaml")) || !strcmp(L->id, "graphql"))) {
                int y = z;
                char want = !strcmp(L->id, "yaml") || !strcmp(L->id, "graphql") || !strcmp(L->id, "asm") ? ':'
                    : !strcmp(L->id, "make")                                                             ? 1
                                                                                                         : '=';
                bool key = want == 1 ? nx == ':' || nx == '=' || nx == '?' || nx == '+' : nx == want;
                if (!key && want == ':' && !strcmp(L->id, "yaml")) {
                    while (y < n && s[y] != ':' && s[y] != '#' && s[y] != '"') y++;
                    if (y < n && s[y] == ':' && (y + 1 == n || s[y + 1] == ' ')) {
                        paint(k, i, y, HK_ATTR);
                        i = y;
                        prev = 'a';
                        continue;
                    }
                }
                if (key) {
                    paint(k, i, j, HK_ATTR);
                    i = j;
                    prev = 'a';
                    continue;
                }
                if (!strcmp(L->id, "asm") && kind == 0) kind = HK_KEYWORD;
            }
            if (f & LF_CSS && !kind) kind = nx == ':' && !(z + 1 < n && s[z + 1] == ':') ? HK_ATTR : 0;
            else if (f & LF_CSS && nx == ':') kind = HK_ATTR;
            if (f & LF_LISP && prev == '(' && !kind) kind = HK_FUNC;
            if (!kind && f & LF_BANG && j < n && s[j] == '!' && !(j + 1 < n && s[j + 1] == '=')) {
                j++;
                kind = HK_FUNC;
            }
            if (!kind && f & LF_FUNC && nx == '(') kind = HK_FUNC;
            if (f & LF_CAP && isupper(c) && (!kind || kind == HK_FUNC)) {
                bool up = m > 1;
                for (int x = i; x < j; x++) up &= !islower((u8)s[x]);
                kind = up && kind != HK_FUNC ? HK_CONST : HK_TYPE;
            }
            if (kind == HK_KEYWORD && prev == '.' && !(f & (LF_NOCASE | LF_LISP))) kind = nx == '(' ? HK_FUNC : 0;
            paint(k, i, j, kind);
            prev = kind == HK_KEYWORD ? 1 : 'a';
            i = j;
            continue;
        }
        if (c == '[' && start && f & LF_KEYS && strcmp(L->id, "json") && strcmp(L->id, "yaml") &&
            strcmp(L->id, "asm") && strcmp(L->id, "make")) {
            int j = i;
            while (j < n && s[j] != ']') j++;
            while (j < n && s[j] == ']') j++;
            paint(k, i, j, HK_HEAD);
            i = j;
            continue;
        }
        if (c == '\\' && i + 1 < n) {
            paint(k, i, i + 2, HK_ESC);
            i += 2;
            continue;
        }
        k[i++] = HK_PUNCT;
        prev = c;
    }
    return st;
}

static int markup(const struct lang *L, const char *s, int n, int st, u8 *k) {  // HTML, XML and PHP
    static const struct lang *js, *css;
    if (!js) {
        js = lang_by_id("js");
        css = lang_by_id("css");
    }
    bool php = !strcmp(L->id, "php"), html = !strcmp(L->id, "html") || php;
    int i = 0;
    static char q;
    while (i < n || (i == 0 && n == 0)) {
        int emb = st & 0xC0, in = st & 0x3F;
        if (emb) {
            const char *end = emb == IN_JS ? "</script" : emb == IN_CSS ? "</style" : "?>";
            int z = i, el = strlen(end);
            while (z < n && (z + el > n || strncasecmp(s + z, end, el))) z++;
            bool open = z >= n;
            in = code(emb == IN_JS ? js : emb == IN_CSS ? css : L, s, i, z, in, k);
            if (open) return emb | in;
            i = z;
            st = 0;
            if (emb == IN_PHP) {
                paint(k, i, i + 2, HK_PRE);
                i += 2;
            }
            continue;
        }
        if (!n) return st;
        if (in >= 1 && in < 16) {
            int j = i;
            while (j < n && !at(s, j, n, "-->")) j++;
            if (j < n) {
                j += 3;
                st = 0;
            }
            paint(k, i, j, HK_COMMENT);
            i = j;
            continue;
        }
        // inside <tag …>; S_RAW and S_BODY: inside <script …> and <style …>
        if (in == S_TAG || in == S_DQ || in == S_SQ || in == S_RAW || in == S_BODY) {
            if (in == S_DQ || in == S_SQ) {
                q = in == S_DQ ? '"' : '\'';
                int j = i;
                while (j < n && s[j] != q) j++;
                if (j < n) {
                    j++;
                    st = S_TAG;
                }
                paint(k, i, j, HK_STRING);
                i = j;
                continue;
            }
            u8 c = s[i];
            if (php && at(s, i, n, "<?")) {
                int j = i + 2;
                while (j < n && isalpha((u8)s[j])) j++;
                if (j < n && s[j] == '=') j++;
                paint(k, i, j, HK_PRE);
                i = j;
                st = IN_PHP;
                continue;
            }
            if (c == '>') {
                k[i++] = HK_TAG;
                st = in == S_RAW ? IN_JS : in == S_BODY ? IN_CSS : 0;
                continue;
            }
            if (c == '"' || c == '\'') {
                int j = i + 1;
                while (j < n && s[j] != c) j++;
                if (j < n) j++;
                else st = in == S_TAG ? (c == '"' ? S_DQ : S_SQ) : in;
                paint(k, i, j, HK_STRING);
                i = j;
                continue;
            }
            if (idc(c) || strchr("-:@#*.", c)) {
                int j = i;
                bool val = false;
                int b = i - 1;
                while (b >= 0 && s[b] == ' ') b--;
                val = b >= 0 && s[b] == '=';
                while (j < n && (idc(s[j]) || (s[j] && strchr("-:@#*.[]()", s[j])))) j++;
                if (j == i) j++;
                paint(k, i, j, val ? HK_STRING : HK_ATTR);
                i = j;
                continue;
            }
            k[i++] = c == '/' || c == '?' ? HK_TAG : HK_PUNCT;
            continue;
        }
        if (at(s, i, n, "<!--")) {
            paint(k, i, i + 4, HK_COMMENT);
            i += 4;
            st = 1;
            continue;
        }
        if (php && at(s, i, n, "<?")) {
            int j = i + 2;
            while (j < n && isalpha((u8)s[j])) j++;
            if (j < n && s[j] == '=') j++;
            paint(k, i, j, HK_PRE);
            i = j;
            st = IN_PHP;
            if (i >= n) return st;
            continue;
        }
        if (s[i] == '<' && i + 1 < n && (isalpha((u8)s[i + 1]) || strchr("/!?", s[i + 1]))) {
            int j = i + 1;
            while (j < n && strchr("/!?", s[j])) j++;
            int w = j;
            while (j < n && (idc(s[j]) || s[j] == '-' || s[j] == ':')) j++;
            paint(k, i, j, HK_TAG);
            st = html && s[i + 1] != '/' && j - w == 6 && !strncasecmp(s + w, "script", 6) ? S_RAW
                : html && s[i + 1] != '/' && j - w == 5 && !strncasecmp(s + w, "style", 5) ? S_BODY
                                                                                           : S_TAG;
            i = j;
            continue;
        }
        if (s[i] == '&') {
            int j = i + 1;
            while (j < n && (isalnum((u8)s[j]) || s[j] == '#')) j++;
            if (j < n && s[j] == ';' && j > i + 1) {
                paint(k, i, j + 1, HK_ESC);
                i = j + 1;
                continue;
            }
        }
        k[i++] = 0;
    }
    return st;
}

static int md(const char *s, int n, int st, u8 *k) {
    int i = 0;
    while (i < n && s[i] == ' ') k[i++] = 0;
    bool fence = at(s, i, n, "```") || at(s, i, n, "~~~");
    if (st == S_FENCE) {
        paint(k, 0, n, fence ? HK_COMMENT : HK_STRING);
        return fence ? 0 : st;
    }
    if (fence) {
        paint(k, 0, n, HK_COMMENT);
        return S_FENCE;
    }
    if (st && st < 16) {
        int j = 0;
        while (j < n && !at(s, j, n, "-->")) j++;
        if (j == n) {
            paint(k, 0, n, HK_COMMENT);
            return st;
        }
        paint(k, 0, j + 3, HK_COMMENT);
        i = j + 3;
    }
    if (i < n && s[i] == '#') {
        int j = i;
        while (j < n && s[j] == '#') j++;
        if (j < n && s[j] == ' ' && j - i <= 6) {
            paint(k, i, n, HK_HEAD);
            return 0;
        }
    }
    if (n - i >= 3 && strchr("-*_=", s[i])) {
        int j = i;
        while (j < n && (s[j] == s[i] || s[j] == ' ')) j++;
        if (j == n) {
            paint(k, i, n, HK_PUNCT);
            return 0;
        }
    }
    if (i < n && s[i] == '>') {
        paint(k, i, i + 1, HK_KEYWORD);
        i++;
    }
    if (i + 1 < n && strchr("-*+", s[i]) && s[i + 1] == ' ') {
        k[i] = HK_KEYWORD;
        i++;
        if (at(s, i, n, " [ ]") || at(s, i, n, " [x]")) {
            paint(k, i, i + 4, HK_CONST);
            i += 4;
        }
    } else {
        int j = i;
        while (j < n && isdigit((u8)s[j])) j++;
        if (j > i && j + 1 < n && (s[j] == '.' || s[j] == ')') && s[j + 1] == ' ') {
            paint(k, i, j + 1, HK_KEYWORD);
            i = j + 1;
        }
    }
    while (i < n) {
        char c = s[i];
        if (at(s, i, n, "<!--")) {
            int j = i;
            while (j < n && !at(s, j, n, "-->")) j++;
            if (j == n) {
                paint(k, i, n, HK_COMMENT);
                return 1;
            }
            paint(k, i, j + 3, HK_COMMENT);
            i = j + 3;
            continue;
        }
        if (c == '`') {
            int m = 1;
            while (i + m < n && s[i + m] == '`') m++;
            int j = i + m;
            while (j + m <= n && memcmp(s + j, s + i, m)) j++;
            if (j + m <= n) {
                paint(k, i, j + m, HK_STRING);
                i = j + m;
                continue;
            }
        }
        if ((c == '*' || c == '_') && !(c == '_' && i && idc(s[i - 1]))) {
            int m = i + 1 < n && s[i + 1] == c ? 2 : 1, j = i + m;
            if (j < n && s[j] != ' ') {
                while (j < n && !(s[j] == c && (m == 1 || (j + 1 < n && s[j + 1] == c)))) j++;
                if (j < n) {
                    paint(k, i, j + m, HK_EMPH);
                    i = j + m;
                    continue;
                }
            }
        }
        if (c == '[') {
            int j = i;
            while (j < n && s[j] != ']') j++;
            if (j + 1 < n && (s[j + 1] == '(' || s[j + 1] == '[' || s[j + 1] == ':')) {
                paint(k, i, j + 1, HK_FUNC);
                i = j + 1;
                char z = s[i] == '(' ? ')' : s[i] == '[' ? ']' : 0;
                j = i;
                while (j < n && (!z || s[j] != z)) j++;
                j = MIN(j + 1, n);
                paint(k, i, j, HK_ATTR);
                i = j;
                continue;
            }
        }
        if (at(s, i, n, "http://") || at(s, i, n, "https://")) {
            int j = i;
            while (j < n && !isspace((u8)s[j]) && s[j] != ')' && s[j] != '>') j++;
            paint(k, i, j, HK_ATTR);
            i = j;
            continue;
        }
        if (c == '\\' && i + 1 < n) {
            k[i] = k[i + 1] = HK_ESC;
            i += 2;
            continue;
        }
        k[i++] = 0;
    }
    return 0;
}

void lang_cmd(char *o, size_t max, const char *f, const char *file, const char *prog, const char *args) {
    size_t n = 0;
    for (; *f && n + 2 < max; f++) {
        const char *s = *f == '%' ? f[1] == 'f' ? shell_quote(file)
                : f[1] == 'o'                   ? shell_quote(prog)
                : f[1] == 'd'                   ? "."
                                                : NULL
                                  : NULL;
        if (s) {
            n += snprintf(o + n, max - n, "%s", s);
            f++;
            n = MIN(n, max - 1);
        } else o[n++] = *f;
    }
    o[n] = 0;
    if (*args) snprintf(o + n, max - n, " %s", args);
}

void lang_hello(const struct lang *L, const char *stem, char name[32], char text[2048]) {
    char x[16];
    snprintf(x, sizeof(x), "%.*s", (int)strcspn(L->exts, " "), L->exts);
    if (!strcmp(L->id, "asm")) strcpy(x, "s");
    snprintf(name, 32, "%s",
        !strcmp(L->id, "make")       ? "Makefile"
            : !strcmp(L->id, "java") ? "Main.java"
                                     : sfmt("%s%s%s", stem, *x ? "." : "", x));
    const char *c = strstr(L->hello, "%c");
    if (c) snprintf(text, 2048, "%.*sMain%s", (int)(c - L->hello), L->hello, c + 2);
    else snprintf(text, 2048, "%s", L->hello);
}

int hl_line(const struct lang *L, const char *s, int n, int st, u8 *k) {
    if (!n && !(st & 0xC0)) return st;
    if (L == &langs[0]) {
        memset(k, 0, n);
        return 0;
    }
    if (L->flags & LF_DIFF) {
        int c = n ? s[0] : 0;
        memset(k, c == '+' ? HK_STRING : c == '-' ? HK_TAG : c == '@' ? HK_FUNC : c == ' ' ? 0 : HK_KEYWORD, n);
        return 0;
    }
    if (L->flags & LF_MD) return md(s, n, st, k);
    if (L->flags & LF_TAGS) return markup(L, s, n, st, k);
    return code(L, s, 0, n, st, k);
}
