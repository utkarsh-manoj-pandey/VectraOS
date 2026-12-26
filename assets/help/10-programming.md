<!-- Programming | code | Programming | language python java rust c c++ javascript go compiler forge editor micro light full pip npm run -->
# Programming

## Write and run

Open [Forge](run:editor), choose a language under “New program”, and press **F5**. The output appears below the text. Mistakes are marked at their lines.

Forge colours more than 50 languages. A folder opens as a project (Ctrl + Shift + O), Ctrl + P jumps to a file, Ctrl + Shift + F searches in all files, and Ctrl + Shift + P lists every command.

## Full and light

Most languages are here twice:

| | Full | Light |
|---|---|---|
| Python | CPython | MicroPython |
| C | GCC | Tiny C |
| C++ | G++ | Micro C++ |
| Java | OpenJDK | Micro Java |
| Rust | rustc and Cargo | Micro Rust |
| JavaScript | Node.js | QuickJS |

The **full** tools are the ones professionals use, without anything left out. The **light** ones start at once and need almost no memory, but know only a part of the language or of its library. They are good for learning and for small programs.

With 4 GB of memory or less, VectraOS chooses the light version by itself. You may always use the full one; you are only told before that a large program could run out of memory. The menu next to Run in Forge switches, and [Languages](run:languages) sets it for all.

[Languages](run:languages) also shows which versions are installed and the first steps in each language.

## Adding packages

| Command | What it does |
|---|---|
| `pip install requests` | A package for Python |
| `npm install express` | A package for the JavaScript project in this folder |
| `cargo add rand` | A package for the Rust project in this folder |
| `go get PATH` | A package for the Go project in this folder |
| `gem install rake` | A package for Ruby |

They go into your home folder, and programs that come with them can be started by name.
