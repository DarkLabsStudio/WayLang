# The WayLang compiler

The compiler is a Go program in `cmd/way` that turns one `.way` file into a native executable. It
does not embed a virtual machine, does not depend on Python, and does not link against LLVM's
libraries: it emits textual LLVM IR and invokes `clang` to assemble and link it.

## Pipeline

```
source
  │  compiler/lexer
  ▼
tokens (with INDENT/DEDENT)
  │  compiler/parser
  ▼
AST
  │  compiler/semantic
  ▼
checked program + per-expression types + call decisions
  │  compiler/ir
  ▼
typed, block-structured IR
  │  compiler/llvm
  ▼
textual LLVM IR
  │  compiler/linker → clang
  ▼
native executable + runtime objects
```

`way check` stops after semantic analysis. `way build --emit-ir` writes the IR next to the
executable so the backend can be inspected without a debugger.

### Packages

| Package | Responsibility |
| --- | --- |
| `compiler/token` | token kinds, keywords, positions, literal scanning helpers |
| `compiler/diag` | diagnostics and source rendering with carets |
| `compiler/lexer` | indentation-aware scanner that emits INDENT/DEDENT |
| `compiler/ast` | syntax tree nodes |
| `compiler/parser` | recursive-descent parser with error recovery |
| `compiler/types` | type representation, identity, assignability, conversions, interface satisfaction |
| `compiler/semantic` | scopes, name resolution, type checking, constant folding, standard library table |
| `compiler/ir` | IR data structures, builder and lowering from the checked AST |
| `compiler/llvm` | LLVM type mapping, IR emission, toolchain discovery, runtime object cache |
| `compiler/linker` | final link, output paths and optional IR file |

Only `compiler/llvm` knows that LLVM exists. `compiler/ir` and everything before it are independent of
the backend, which keeps the middle end testable without a toolchain installed.

## Front end

### Lexer

The lexer tracks a stack of indentation widths. At the start of each logical line it compares the
new indentation with the stack and emits `INDENT` or one or more `DEDENT` tokens. Tabs and spaces are
counted according to their own rules; mixing them at one level is an error. Blank lines and comment
lines are skipped without touching the stack.

Every token carries a `token.Pos` with file, line and column. Diagnostics render the line and a caret
under the column, so errors from any stage point at real source.

### Parser

The parser is hand-written recursive descent. Each construct has a dedicated function, and errors are
recorded rather than thrown: the parser synchronizes on statement boundaries so one run can report
several independent problems. The AST preserves source positions on declarations, statements and
expressions for later diagnostics.

Indentation determines block structure, so the parser consumes `INDENT`, parses statements until
`DEDENT`, and rejects an empty or misindented block.

### Semantic analysis

`semantic.Check` walks the AST with a scope stack and produces a `semantic.Program` containing:

- the resolved struct, interface and function declarations;
- the type of every expression and the symbol of every variable;
- a `CallInfo` for every call site, distinguishing a direct function call, a method call, an
  interface dispatch, a builtin or a standard library function;
- referenced imports and the standard packages they resolve to.

Types are compared with `types.Identical`, assigned with `types.Assignable` and converted with
`types.Convertible`. Interfaces are checked structurally with `types.Implements`, which compares
method signatures exactly.

Constant folding evaluates integer, float, boolean and string operations whose operands are constant,
including unary minus, so `const` declarations and array lengths can be validated at compile time.

Capture analysis runs while bodies are checked. A reference from an anonymous function to a variable
owned by an enclosing function marks that symbol as `Captured` and appends it to the `Captures` of
every function between the owner and the reference. A symbol appears in each such list once, in a
stable order, which is what lets the closure's creation site and its body agree on the environment
layout — including a variable that is only touched several closures deep.

## Middle end

`compiler/ir` defines a typed, block-structured representation. It is not SSA: each function is a
list of basic blocks, and blocks contain instructions that operate on whole semantic values.

```go
type Block struct {
    Name       string
    Insts      []Inst
    Terminated bool
    Term       Inst // Ret, Jump or Branch
}
```

Values are temporaries, constants, functions, closure records, globals or addresses. Aggregates and
addressable locals live in stack slots created by `Alloca`; LLVM's `mem2reg` promotes the scalars
that can be promoted, so the IR stays simple without giving up optimization. Variables captured by a
closure use a one-element `SeqAlloc` heap cell instead of an `Alloca`, so the same load/store
instructions keep working while the storage survives the frame.

Instruction set:

| Category | Instructions |
| --- | --- |
| Storage | `Alloca`, `Load`, `Store`, `FieldAddr`, `ElemAddr`, `GlobalAddr`, `FuncAddr` |
| Computation | `Arith`, `Compare`, `Convert` |
| Calls | `Call` (direct or indirect), `IfaceCall` |
| Aggregates | `Extract`, `MakeSlice`, `AppendSlice`, `MakeStruct`, `Box`, `Unbox`, `SeqAlloc`, `MapNew` |
| Control | `Ret`, `Jump`, `Branch` |

Lowering (`compiler/ir/lower.go`) walks statements and builds blocks. It is responsible for:

- short-circuit evaluation of `&&` and `||` with real branches;
- `if`/`elif`/`else` and `while` chains;
- three-clause `for` and `in` iteration over ranges, slices, arrays, maps and strings;
- `switch` as a comparison chain with a default block;
- multiple results as tuples, unpacked at the assignment site;
- `defer` as a queue of calls replayed before every return;
- boxing values assigned to `any` or to an interface, including method receivers;
- `append`: each appended value is materialised in a stack slot (after element coercion, so a
  literal adopts a float or `any` element type), then an `AppendSlice` instruction passes the slice
  header, a pointer to that slot and the element type to the runtime;
- GC safepoints at statement boundaries;
- closures: a captured variable is allocated as a one-element heap cell instead of a stack slot, a
  function literal allocates an environment array of pointers to those cells and a `{ fn, env }`
  closure record, and an anonymous function loads its captured cells from a hidden trailing argument
  at entry. Named functions used as values get a static closure record with a null environment.

## Backend

`compiler/llvm` maps the IR to textual LLVM IR using opaque pointers, so it works with LLVM 15 and
newer without typed-pointer syntax.

### Type mapping

| WayLang | LLVM |
| --- | --- |
| `int` | `i64` |
| `float` | `double` |
| `bool` | `i1` |
| `byte` | `i8` |
| `rune` | `i32` |
| `string` | `ptr` to a `{ i64 len; i8 bytes[] }` payload |
| `[N]T` | `[N x T]` |
| `[]T` | `%way.slice = type { ptr, i64, i64 }` |
| `map[K]V` | `ptr` to a runtime map |
| struct | named type `%struct.<Name> = type { ... }` in field order |
| `func(...)` | `ptr` to a `{ ptr fn, ptr env }` closure record |
| `any`, interface | `%way.box = type { ptr, ptr }` |

Runtime type information is `%way.ti = type { ptr name, i64 kind, i64 nslots, ptr methods }`. The
`methods` field points at an array of function pointers; `nslots` is the program-wide number of
interface method slots, and each slot is assigned once so a call site and an implementation agree.

String constants are emitted as `{ i64, [N x i8] }` with a trailing NUL, which is layout-compatible
with the runtime's string payload.

### Calling convention details

WayLang's generated code and the C runtime must agree on how aggregates cross the boundary. On Win64
the C compiler passes and returns aggregates larger than eight bytes indirectly, so:

- `%way.box` values passed to dynamic runtime helpers (`way_any_add`, `way_any_eq`, ...) are declared
  as `ptr byval(%way.box)`;
- dynamic helpers that return a box use `ptr sret(%way.box)` and the caller loads the result;
- runtime functions that return an aggregate take a hidden destination pointer and are declared
  `ptr sret(<type>)`: `way_os_args` returns `%way.slice`, while `way_os_read_file` and
  `way_os_read_line` return tuples that lower to `{ ptr, ptr }` and `{ ptr, i1 }`. The caller loads the
  aggregate from that slot; `way_os_write_file` returns a single pointer, so it needs no slot;
- `way_slice_append` takes the destination header as a hidden first pointer and otherwise only
  pointers and integers, so no aggregate crosses the C boundary by value:
  `void way_slice_append(WaySlice *out, void *data, int64_t len, int64_t cap, const void *elem, int64_t elem_size)`.
  The emitter fills `elem_size` from its type-size helper, which uses a constant `getelementptr`
  expression for aggregates so struct, array and slice elements are copied at their real size.

Between generated WayLang functions, `%way.box` values are passed by value, since both sides are
emitted by the same backend and the convention is self-consistent. Keeping the runtime-facing
convention explicit in the emitter is what makes the ABI work on Windows and System V alike.

Other emitter responsibilities:

- unique SSA names for values built by multiple returns (`ret.N.k`);
- `defined()` tracking so a runtime function is declared once and never after its definition;
- interface dispatch as a load from the `%way.ti.methods` table plus a slot offset, then an indirect
  call with the boxed data pointer as the implicit receiver;
- map creation with the hash and equality functions selected from the key type
  (`way_hash_str`/`way_eq_str`, `way_hash_int`/`way_eq_int`, `way_hash_bool`/`way_eq_bool`);
- indirect calls: a function value is a closure record, so a call loads the code pointer and the
  environment pointer from it, appends the environment as the last argument, and calls indirectly.
  A null environment is passed for functions that capture nothing, and the matching anonymous
  function simply ignores the argument.

## Toolchain and linking

`llvm.FindToolchain` locates `clang` in this order:

1. `WAY_LLVM`, either a clang executable or an LLVM directory containing `bin/`;
2. `clang` on `PATH`;
3. `.toolchain/*/bin/clang` under the project (the bundled llvm-mingw toolchain);
4. platform defaults such as `/usr/bin/clang` or `C:\Program Files\LLVM\bin\clang.exe`.

`llvm.FindRoot` locates the directory containing `runtime/runtime.h`, checking `WAY_ROOT`, the working
directory and the executable's directory, then walking up to eight parents.

The runtime is compiled separately from C sources listed in `llvm.RuntimeSources`:

```
runtime/memory/memory.c
runtime/gc/gc.c
runtime/dynamic/dynamic.c
runtime/builtins/strings.c
runtime/builtins/collections.c
runtime/builtins/app.c
runtime/scheduler/scheduler.c
```

Each object is cached in `build/rt/` and rebuilt when its source is newer. The generated IR is
written to a temporary directory, then `clang -O2 module.ll <objects...> -o <output>` produces the
executable (`-lm` is added on non-Windows systems). On Windows clang appends `.exe` to the output
path, so the CLI normalizes the reported path.

## Adding a language feature

A feature typically touches these layers, in order:

1. `compiler/token` if new syntax is needed.
2. `compiler/ast` for the node, and `compiler/parser` to build it.
3. `compiler/semantic` to resolve and type it; record any decision the backend needs in `CallInfo` or
   the program tables.
4. `compiler/ir` to lower it to existing instructions, adding a new instruction only when the
   existing set cannot express it.
5. `compiler/llvm` to emit any new instruction or runtime call.
6. `runtime/` if it needs a new runtime entry point, declared in `runtime/runtime.h`.
7. `tests/` with a program that fails before the change and passes after it.

Run `go test ./...`, then `way test tests`, then the specific new program. If the change affects
allocation, also run the collector stress test with `WAY_GC_THRESHOLD_BYTES=4096`.

## Debugging

- `way check` isolates front-end errors from backend errors.
- `way build --emit-ir=out.ll` writes the IR; `clang -O2 out.ll <runtime objects> -o out` reproduces
  the link manually.
- A crash before any output usually means a bad link or a missing runtime symbol; clang reports the
  undefined symbol.
- A crash inside the collector is usually a missing root: check that any value held across a
  statement is stored in a stack slot or registered global rather than kept only in a register.
- `way version` prints the clang version actually used, which matters when reporting backend bugs.

## Determinism

Emission is deterministic: functions, globals, type information and string literals are emitted in
stable order, and string symbols are numbered in first-use order. Two builds of the same source with
the same toolchain produce the same IR.
