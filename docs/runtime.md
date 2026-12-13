# The WayLang runtime

The runtime is a small C library linked into every WayLang executable. It provides allocation, the
garbage collector, strings, slices, maps, dynamic `any` values, errors, printing and the operating
system, time and math functions. It is plain C11 with no external dependencies beyond the C library
and, on Windows, the Win32 API.

Generated code and the runtime agree on the declarations in `runtime/runtime.h`. The compiler emits
calls to these symbols; nothing else links them together.

## Entry point

The C `main` in `runtime/builtins/app.c` is the process entry point:

```c
int main(int argc, char **argv) {
  way_rt_init(argc, argv);
  way_user_main();      // emitted by the compiler for the user's func main()
  fflush(stdout);
  return 0;
}
```

`way_rt_init` records the stack base used by the collector, saves `argc`/`argv` for `os.args`, and
reads `WAY_GC_THRESHOLD_BYTES`. The compiler lowers user code into `way_user_main`; a WayLang `main`
never sees process arguments directly, which is why `os.args()` exists.

`os.exit(code)` flushes and terminates the process. `way_fatal` prints
`file:line: runtime error: ...` to stderr and exits with status 1; it is used for out-of-memory
conditions, bounds violations, nil maps and other unrecoverable faults.

The compiler stores the source position of a statement in `way_cur_file` and `way_cur_line` before
the statement runs. `way_fatal` prints those values, so an abort names the `.way` file and line of the
statement that failed. Before the first statement the file is null and the message has no prefix.
The position is per statement, not per subexpression.

## Files and standard input

Three `os` functions in `runtime/builtins/app.c` touch the file system and standard input:

| Symbol | Behavior |
| --- | --- |
| `way_os_read_file` | reads the whole file into a managed string, or sets an error |
| `way_os_write_file` | writes the string's bytes in binary mode; returns null on success |
| `way_os_read_line` | reads one line from `stdin` without its newline; reports end of input |

Reading grows a `malloc` buffer by doubling, then copies it once into a `way_str_from_bytes` payload,
so the returned text is an ordinary managed string and survives collection. Writing copies the bytes
out of the string payload directly. Both sides use `fopen` with `"rb"`/`"wb"`, so no newline
translation happens and files round-trip byte for byte; `read_line` strips a trailing `\r` for CRLF
input on systems that do not translate it. Paths come from managed strings whose bytes are already
NUL-terminated, so they are handed to the C library without copying.

Failures are ordinary error values built with `way_error_new`, never `way_fatal`, so a program can
check the second result of `os.read_file` or the single result of `os.write_file` and decide what to
do. A missing file therefore returns an empty string plus an error, which distinguishes it from an
existing empty file.

The multi-value results travel through hidden pointers (`WayStrErr` is `{ value, err }`,
`WayStrBool` is `{ value, ok }`), because neither System V nor Win64 returns a multi-word aggregate the
same way. The compiler declares these entry points with a leading `ptr sret(...)` and loads the result,
keeping the C boundary pointer-only.

The string parse helpers in `runtime/builtins/strings.c` use the same ABI. `WayIntErr` is
`{ value, err }` with an `int64_t` value, and `WayFloatErr` is `{ value, err }` with a `double` value.
`way_strings_parse_int` and `way_strings_parse_float` share their scanning rule with
`way_str_to_int` and `way_str_to_float`: one number must fill the whole trimmed string. The
conversions call `way_fatal` on bad text; the parse helpers return an error value instead, so the
program keeps control of its input.

## Object layout

Every managed allocation begins with a 32-byte header followed by the payload; generated code and the
runtime only ever see the payload pointer.

| Offset | Field | Type | Meaning |
| --- | --- | --- | --- |
| 0 | `magic` | `uint64_t` | `0x5741594F424A3031` ("WAYOBJ01") |
| 8 | `mark` | `uint32_t` | collector mark bit |
| 12 | `kind` | `uint32_t` | dynamic kind tag |
| 16 | `size` | `int64_t` | payload size in bytes |
| 24 | `ti` | `WayTypeInfo *` | runtime type information, or null |

`way_obj_of(payload)` subtracts the header size; `way_payload_of(obj)` adds it. Payloads are zeroed
on allocation.

### Kinds

| Value | Kind | Produced by |
| --- | --- | --- |
| 1 | `int` | boxed integer |
| 2 | `float` | boxed float |
| 3 | `bool` | boxed boolean |
| 4 | `string` | string allocation |
| 5 | `struct` | boxed struct, `any` holding a struct |
| 6 | `slice` | sequence allocation, map storage arrays |
| 7 | `map` | map object |
| 8 | `error` | `error("...")` |
| 9 | `func` | boxed function value |
| 10 | `iface` | interface value |

These numbers are shared with the backend and with `type(x)`.

## Allocation

`way_alloc(payload_size, kind, ti)` mallocs the header and payload, initializes the header, zeroes the
payload, adds the object to a growable object table and to a hash set of payload pointers, and adds
its payload bytes to the live-byte counter. Allocation never triggers a collection; that is the
collector's job at a safepoint.

- `way_box_new(size, ti)` allocates using the kind from the type information.
- `way_seq_alloc(count, elem_size)` allocates a zeroed array of elements, kind `slice`; count `<= 0`
  returns null.
- `way_box_assert(data, actual, expected)` validates that a box holds the requested concrete type and
  aborts otherwise.

The pointer set is what makes conservative scanning safe: the collector only treats a word as a
reference when it exactly matches the payload pointer of a tracked allocation.

## Garbage collector

The collector is mark-and-sweep with a precise safepoint and conservative tracing.

### Safepoints

The compiler emits `way_gc_safepoint()` at statement boundaries. That is the only point at which a
collection may start:

```c
void way_gc_safepoint(void) {
  if (gc_pending && heap_bytes > next_gc) {
    way_gc_collect();
  }
}
```

The invariant that makes this sound: at a statement boundary every live reference is reachable from a
stack slot, a registered global, or a reachable heap object. Values are not kept only in registers
across a statement.

### Roots

`way_gc_mark_roots` marks from three sources:

1. **Saved registers.** `setjmp` copies the callee-saved register set into a local `jmp_buf`, which is
   scanned word by word.
2. **The native stack.** Everything between the current frame and the stack base recorded by
   `way_rt_init` is scanned.
3. **Registered globals.** The compiler calls `way_register_global(&g)` during startup for every
   package-level variable, and each registered address is dereferenced and checked.

### Tracing

Marked objects are pushed on an explicit mark stack and drained iteratively, so deep object graphs do
not recurse. For each object the collector scans its payload conservatively, word-aligned, looking for
pointers into the set of tracked payloads. Strings and errors are skipped because their payloads hold
no references.

Conservative heap scanning means the collector does not need per-type field maps: a struct with a
`string` and a slice keeps both alive because their pointers are in the payload. The cost is that a
word that happens to equal a live payload address keeps that object alive; this is the standard
trade-off for a non-moving collector without stack maps.

### Sweep

After marking, `way_mem_sweep` walks the object table once: marked objects are kept and their mark
bit is cleared, unmarked objects are freed and their magic is cleared. The pointer set is rebuilt from
the survivors, and dead addresses cannot linger in it.

The next threshold is `max(2 * live_bytes, 1 MiB)`. `WAY_GC_THRESHOLD_BYTES` overrides the initial
threshold; values at or below 1024 are ignored. Setting it low (for example `4096`) forces frequent
collections and is how the test suite stresses the collector:

```console
$ WAY_GC_THRESHOLD_BYTES=4096 ./way run tests/gc_test.way
```

`way_gc_collection_count()` and `way_gc_live_bytes()` expose collector statistics to runtime code and
to tests.

### Properties and limits

- Objects never move, so references remain valid and cycles are collected without pointer fixups.
- Collection is stop-the-world and single-threaded.
- There is no generational or incremental mode; the collector is simple by design.
- Because scanning is conservative, a spurious integer that aliases a payload address can delay a
  collection, but it cannot corrupt memory.

## Strings

A string payload is `{ int64_t len; char bytes[]; }`. The bytes are UTF-8 and are followed by a NUL so
they can be handed to C functions without copying. `len` is the byte length, not the rune count;
rune-aware helpers (`way_str_rune_len`, `way_str_rune_at`) exist for iteration.

Operations include creation from C strings and bytes, length, concatenation, comparison, equality,
byte indexing, substring, rune access, conversions to and from `int`, `float`, `bool`, `byte` and
`rune`, and the `strings` package functions in `runtime/builtins/strings.c`.

## Slices

A slice is a value `{ void *data; int64_t len; int64_t cap; }`. `data` points at a GC-managed array
created by `way_seq_alloc`, `len` is the number of elements in use and `cap` the allocated capacity.
Slices are passed and returned by value; assignment copies the three words, not the elements. Bounds
checks are emitted by the compiler and call `way_bounds_check` on failure.

`way_slice_append` grows a slice by one element. It receives the old header's words separately (so
no aggregate crosses the C ABI by value), writes the new header through an out pointer, and copies
the element with `memcpy`. When `len` has reached `cap` it allocates a new `way_seq_alloc` array of
twice the capacity (four elements for an empty slice), copies the live elements, and appends into
the new array. The old array is left untouched, so any slice still pointing at it keeps working;
because allocation never triggers a collection and the collector scans the native stack, the new
array is already reachable when a safepoint can next run.

## Closures

A function value is a pointer to a two-word record `{ void *fn; void *env; }`. Records for function
literals are allocated with `way_seq_alloc`; a named function used as a value gets a static constant
record with a null environment.

`env` points at a `way_seq_alloc` array of pointers, one per captured variable, and each of those
points at a one-element heap cell holding the variable itself. Captured variables therefore live on
the collected heap, which is what lets a closure outlive the stack frame that created it, and writes
through either the closure or the declaring function reach the same cell.

No collector changes are needed: cells, environments and records are ordinary objects, and payloads
are scanned conservatively, so a captured string, slice or struct keeps its referents alive for as
long as the closure is reachable. Cells are zeroed on allocation, like every other payload.

## Dynamic values

`any` and interfaces are represented as:

```c
typedef struct { void *data; WayTypeInfo *ti; } WayAny;
```

`data` points at a managed cell holding the concrete value (or at the value itself for heap-backed
kinds such as strings), and `ti` describes it:

```c
typedef struct WayTypeInfo {
  const void *name;   // a WayLang string object
  int64_t kind;       // one of the kind tags above
  int64_t nslots;     // program-wide interface slot count
  void **methods;     // vtable, or null
} WayTypeInfo;
```

Primitive type information is static in `runtime/dynamic/dynamic.c`; struct and interface type
information and vtables are emitted by the compiler and passed to boxing calls. `types[].name` points
at a payload laid out like a string, so `type(x)` can return it directly.

`runtime/dynamic/dynamic.c` implements arithmetic, negation, equality and ordering for boxed values.
The operations dispatch on the dynamic kind, promote integers to floats where a float is involved, and
report incompatible operands as runtime errors. `way_any_to_string` renders any boxed value for
printing and f-strings.

Constructing an error uses `way_error_new(message)`. Errors are managed objects of kind `error` and
compare equal to `nil` when absent.

## Maps

A map is a managed object of kind `map` containing:

```c
struct WayMap {
  int64_t ksize, vsize;
  uint64_t (*hash)(const void *);
  bool (*eq)(const void *, const void *);
  int64_t count, cap, used;
  unsigned char *state;   // 0 empty, 1 full, 2 tombstone
  void *keys, *vals;      // GC-managed byte arrays
};
```

- Collisions use linear probing.
- Growth happens when `used` exceeds three quarters of `cap`; the table doubles and rehashes full
  slots, dropping tombstones.
- `keys` and `vals` are managed arrays of `ksize`/`vsize` bytes per slot, so the conservative collector
  keeps strings and aggregates stored in the map alive.
- Keys and values are copied by value (`memcpy`) into the table.
- Hashing is selected by the compiler: FNV-1a plus a 64-bit finalizer for strings, a 64-bit mix for
  integers, and two constants for booleans.

Deletion is implemented at the table level (tombstones are handled by lookup and insertion) but is not
exposed in the language yet.

## Builtins and standard library

| File | Contents |
| --- | --- |
| `runtime/builtins/app.c` | entry point, `way_fatal`, `os`, `time`, `math` |
| `runtime/builtins/strings.c` | string construction, conversion and the `strings` package |
| `runtime/builtins/collections.c` | maps, hashing, equality, slice growth |
| `runtime/dynamic/dynamic.c` | boxing, dynamic operators, type names, errors |
| `runtime/memory/memory.c` | allocation, object table, roots, safepoints, startup |
| `runtime/gc/gc.c` | mark and sweep |
| `runtime/scheduler/scheduler.c` | placeholder; there is no concurrency yet |

The mapping from WayLang function to C symbol lives in `compiler/semantic/std.go`, not in the runtime.
Adding a standard library function means:

1. implement it in the appropriate C file and declare it in `runtime/runtime.h`;
2. add a `types.Func` signature and runtime symbol to `compiler/semantic/std.go`;
3. if it returns or takes an aggregate by value, make sure the emitter's ABI handling matches;
4. add a test program under `tests/`.

Builtins (`print`, `println`, `len`, `range`, `type`, `error`) are not ordinary functions: semantic
analysis records them as `CallBuiltin` and lowering emits specialized IR rather than a library call.

## Portability

The runtime is C11. `runtime/builtins/app.c` isolates the platform differences for time and sleeping
behind `_WIN32`; everything else uses the standard library. The collector uses `setjmp` for register
capture, which is portable across the toolchains WayLang supports. There is no assembly and no
platform-specific stack unwinding.
