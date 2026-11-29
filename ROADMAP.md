# WayLang roadmap

WayLang 0.1.0 is a working ahead-of-time compiler: `.way` sources are lexed, parsed, type-checked,
lowered to LLVM IR and linked with a C runtime into native executables. There is no interpreter and
no Python dependency. This roadmap records what is finished, what comes next, and what is
deliberately out of scope for now.

The rule that governs every item below: a feature counts as done only when it compiles, runs, and is
covered by an end-to-end test under `tests/`. A construct that is not implemented must produce a
diagnostic, never be silently ignored.

## Completed

### Front end

- [x] Indentation-aware lexer with INDENT/DEDENT tokens, `#` comments and line continuation rules.
- [x] Diagnostics with file, line, column, the offending source line and a caret.
- [x] Recursive-descent parser for declarations, statements and expressions, with error recovery so
      one run reports several problems.
- [x] Name resolution, type checking, constant folding and structural interface satisfaction.
- [x] Capture analysis: free variables of anonymous functions become closure captures, threaded
      through every enclosing literal so nested closures can rebuild their environment.
- [x] Gradual typing through `any`, with boxing and dynamic operators at runtime.

### Middle end and backend

- [x] Typed, block-structured IR with explicit allocas, loads, stores, calls and control flow.
- [x] Lowering of structs, interfaces, slices, arrays, maps, methods, multiple results and `defer`.
- [x] Slice growth with `append`: the runtime doubles the backing array when it is full and the
      compiler passes the element size, so any element type works, including structs and `any`.
- [x] Closures: captured variables live in heap cells, each closure is a `{ fn, env }` record, and
      anonymous functions receive their environment as a hidden trailing argument.
- [x] Textual LLVM IR emission with opaque pointers, named struct types, type information and vtables.
- [x] Toolchain discovery and linking through `clang`, with the runtime compiled and cached locally.
- [x] GC safepoints emitted at statement boundaries.

### Runtime

- [x] Mark-and-sweep collector with a 32-byte object header and no moving of live objects.
- [x] Conservative root scanning of the native stack, saved registers and registered globals.
- [x] Strings, slices, open-addressing maps with tombstones, dynamic `any` values and errors.
- [x] Builtins for printing, bounds checks, `os`, `time`, `math` and `strings`.
- [x] File and standard-input I/O: `os.read_file`, `os.write_file` and `os.read_line` return errors as
      values, so a missing file or an unwritable path is something a program can handle.

### Tooling

- [x] `way run`, `build`, `check`, `fmt`, `test`, `init`, `mod tidy`, `get`, `version`.
- [x] `--emit-ir` for inspecting generated LLVM IR.
- [x] End-to-end programs covering language features, closures and collector stress.

## Next

These are the highest-value gaps; each is self-contained enough to land independently.

1. **Method values.** `f := p.method` needs a bound-receiver closure; the `{ fn, env }` mechanism
   closures already use is the natural home for the receiver, so this is now mostly front-end work.
2. **`any` narrowing.** Add type assertions so a boxed value can be recovered as a concrete type,
   with a checked failure path. The runtime already validates boxes in `way_box_assert`; the missing
   pieces are syntax, semantic rules and IR.
2. **Map deletion and richer keys.** `delete(m, k)` is already supported internally by the tombstone
   table; it needs a builtin, a runtime entry point and tests. Float and struct keys need hash and
   equality functions emitted per type.
3. **Full range bounds.** `range` currently takes a single upper bound. `range(lo, hi)` and an
   optional step are small parser and lowering changes.
4. **Syntax-preserving `way fmt`.** The current implementation normalizes line endings, trailing
   whitespace and the final newline. A real formatter should print from the AST, which means
   attaching comments to nodes first.
5. **Test assertions.** The runner treats a non-zero exit status as failure. A small `assert`
   builtin or a `testing` package would make failures readable without changing that contract.
6. **Concurrency.** `runtime/scheduler` is an explicit placeholder. Goroutine-like tasks and
   channels require a scheduler, stack management and collector cooperation (each task's stack must
   be scanned), so this is a design task before it is a coding task.

## Later

- **Modules.** `import` resolves only standard packages; `way get` reports the limitation. Real
  modules need a manifest format beyond `way.mod`, path resolution, caching and version selection.
- **Generics.** Type parameters for functions, structs and interfaces, with monomorphization in the
  backend or a boxed uniform representation.
- **Standard library growth.** Formatting beyond f-strings, sorting, more `strings` and `math`
  functions, file deletion, and a `bytes`-style API.
- **Optimization passes.** The pipeline currently relies on `clang -O2` over straightforward IR.
  Inlining decisions, escape analysis and fewer allocas would reduce both code size and GC pressure.
- **Better debug information.** Emitting DWARF line tables that map machine code back to `.way`
  lines would make native debuggers usable.
- **Self-hosting exploration.** Once modules and generics exist, writing part of the toolchain in
  WayLang becomes a realistic long-term goal.

## Non-goals

- A tree-walking interpreter or a transpiler to another high-level language. WayLang compiles to
  native code; that is the point.
- Syntax compatibility with Python or Go. The language borrows indentation and keywords, not
  semantics or libraries.
- A JIT. Ahead-of-time compilation keeps the runtime small and the deployment story simple.
- Garbage collection that moves objects. Non-moving collection keeps interior references and the
  conservative stack scan sound without per-type stack maps.

## Compatibility policy

The language is pre-1.0, so syntax may change. Changes that break existing programs should be
recorded in the commit message and, once there are users, in a changelog. The standard library is
additive: functions are not removed or given incompatible signatures without a deprecation note.

## Verifying a change

```console
$ go test ./...          # lexer, parser and semantic suites
$ go build -o way ./cmd/way
$ ./way test tests       # end-to-end programs
$ WAY_GC_THRESHOLD_BYTES=4096 ./way run tests/gc_test.way
```

A pull request that adds a language feature should add a program to `tests/` that fails before the
change and passes after it. A pull request that fixes a bug should include the smallest program that
reproduces it.
