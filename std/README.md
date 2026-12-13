# The WayLang standard library

WayLang ships a small standard library. It is not written in WayLang: each package is a typed
signature table in the compiler that maps onto a C function in the runtime, so calls compile to
direct native calls with no wrapper overhead.

This directory holds the documentation for those packages. The implementations live in `runtime/`
because they are part of the runtime linked into every program.

## Packages

| Import | Purpose |
| --- | --- |
| `strings` | case conversion, trimming, searching and repetition |
| `math` | square root, powers, rounding, absolute value, integer min/max |
| `os` | process exit, environment variables, program arguments |
| `time` | wall-clock milliseconds and sleeping |

An import is written as a path and used through its base name:

```way
package main

import "strings"
import "math"

func main():
    println(strings.upper("quiet"))
    println(f"{math.sqrt(16.0)}")
```

Every import must resolve to one of the packages above. `way mod tidy` checks this and reports the
unresolved import; external modules are not supported yet.

## Signatures

### `strings`

| Function | Signature | Notes |
| --- | --- | --- |
| `upper` | `upper(s: string) -> string` | ASCII case conversion |
| `lower` | `lower(s: string) -> string` | ASCII case conversion |
| `trim` | `trim(s: string) -> string` | removes leading and trailing whitespace |
| `contains` | `contains(s: string, sub: string) -> bool` | substring test |
| `has_prefix` | `has_prefix(s: string, prefix: string) -> bool` | prefix test |
| `has_suffix` | `has_suffix(s: string, suffix: string) -> bool` | suffix test |
| `index` | `index(s: string, sub: string) -> int` | byte offset of the first match, or -1 |
| `replace` | `replace(s: string, old: string, new: string) -> string` | replaces all occurrences |
| `repeat` | `repeat(s: string, n: int) -> string` | concatenates `n` copies |
| `parse_int` | `parse_int(s: string) -> (int, error)` | the whole trimmed string must be an integer; zero plus an error otherwise |
| `parse_float` | `parse_float(s: string) -> (float, error)` | the whole trimmed string must be a number; zero plus an error otherwise |

### `math`

| Function | Signature |
| --- | --- |
| `sqrt` | `sqrt(x: float) -> float` |
| `pow` | `pow(base: float, exp: float) -> float` |
| `floor` | `floor(x: float) -> float` |
| `ceil` | `ceil(x: float) -> float` |
| `round` | `round(x: float) -> float` |
| `abs` | `abs(x: float) -> float` |
| `min` | `min(a: int, b: int) -> int` |
| `max` | `max(a: int, b: int) -> int` |

### `os`

| Function | Signature | Notes |
| --- | --- | --- |
| `exit` | `exit(code: int)` | flushes output and terminates the process |
| `getenv` | `getenv(name: string) -> string` | empty string when unset |
| `args` | `args() -> []string` | arguments after the executable name |
| `read_file` | `read_file(path: string) -> (string, error)` | whole file; empty string plus an error on failure |
| `write_file` | `write_file(path: string, data: string) -> error` | nil on success, an error otherwise |
| `read_line` | `read_line() -> (string, bool)` | one line from standard input, without the newline; `false` at end of input |

### `time`

| Function | Signature | Notes |
| --- | --- | --- |
| `now` | `now() -> int` | milliseconds since the Unix epoch |
| `sleep` | `sleep(ms: int)` | suspends the process |

## Builtins

These are part of the language rather than an import:

| Builtin | Signature | Notes |
| --- | --- | --- |
| `print` | `print(value...)` | space-separated arguments, no trailing newline |
| `println` | `println(value...)` | space-separated arguments, trailing newline |
| `len` | `len(x) -> int` | bytes for strings, element count for arrays, slices and maps |
| `range` | `range(n)` | yields `0 .. n-1` |
| `type` | `type(x) -> string` | static type name; dynamic type name for `any` and interfaces |
| `error` | `error(msg: string) -> error` | creates an error value |

## How a library function is implemented

Three pieces cooperate:

1. **The signature table.** `compiler/semantic/std.go` defines each package, its function signatures
   and the C symbol the call lowers to. Semantic analysis resolves `strings.upper` to that entry and
   records a `CallStd` decision.
2. **The runtime implementation.** The C function lives in `runtime/builtins/` (or `dynamic/` for
   value operations) and is declared in `runtime/runtime.h`. The compiler emits a direct call to the
   recorded symbol.
3. **The ABI.** Functions taking or returning `string`, `[]T`, `any` or a struct must match the
   emitter's representation: `string` and maps are `ptr`, slices are `%way.slice`, and aggregate
   arguments to runtime helpers may need `byval`/`sret` (see `docs/compiler.md`).

### Adding a function

1. Implement it in C and declare it in `runtime/runtime.h`. Use `way_alloc`/`way_seq_alloc` for any
   returned managed value so the collector sees it.
2. Add the entry to the package in `compiler/semantic/std.go` with its parameter and result types.
3. Add a program under `tests/` that calls it and checks the result, then run:

```console
$ go build -o way ./cmd/way
$ ./way test tests
```

If the function returns an aggregate, check the generated IR with `way build --emit-ir` and run the
program on Windows as well: the Win64 aggregate convention is the usual place for a mismatch to
appear.

The I/O functions use binary mode and return their failures as values instead of terminating the
process. A missing file therefore reads as `("", error(...))`, which is why the two-result form
matters: an empty file is `("", nil)`.

## What is not here yet

Formatted printing beyond f-strings, sorting, a `bytes` type, random numbers, deleting files and an
assertion or testing package. `ROADMAP.md` tracks them. Until they exist, programs use the builtins,
the four packages above, and the language itself.
