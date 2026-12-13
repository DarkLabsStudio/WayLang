# The WayLang language

This is the reference for the language as implemented. It describes what the compiler accepts today;
anything outside it is rejected with a diagnostic. See [the roadmap](../ROADMAP.md) for what is
planned, and the [README](../README.md) for the short tour.

## Source files

A program is one `.way` file. It begins with a package clause:

```way
package main

import "strings"
import "math"
```

`package main` is required. Imports name standard packages and become available under their base
name; `strings.upper` calls the function `upper` in package `strings`. Aliasing is not supported yet.
`way mod tidy` validates that each import resolves to a standard package.

### Lexical rules

- Blocks are introduced by `:` and are indented relative to the line that opens them.
- Indentation is significant. Tabs and spaces may not be mixed at the same level.
- Blank lines and comments do not affect indentation.
- `#` starts a comment that runs to the end of the line.
- Identifiers are letters, digits and `_`, and may not start with a digit.
- String literals use double quotes. F-strings are prefixed with `f`.
- Integer and floating-point literals use decimal notation; `1` is an `int` and `1.5` is a `float`.

A dedent closes the current block. A line that is dedented to a level that matches no open block is a
compile error pointing at the offending line.

## Types

| Type | Meaning |
| --- | --- |
| `int` | 64-bit signed integer |
| `float` | 64-bit IEEE-754 floating point |
| `bool` | `true` or `false` |
| `string` | immutable UTF-8 byte sequence |
| `byte` | 8-bit unsigned value |
| `rune` | Unicode code point (`int32`) |
| `error` | an error value produced by `error("...")`; nil when absent |
| `any` | dynamically typed value carrying a runtime type tag |
| `[N]T` | fixed-size array |
| `[]T` | slice |
| `map[K]V` | hash map; keys are `string`, `int` or `bool` |
| `struct` | named product type with declared fields |
| `interface` | structural set of method signatures |
| `func(P, ...) -> R` | function value |
| `void` | the absence of a result |

`nil` is the absent value for `error`, `any`, slices, maps, function values and interfaces.

### Zero values

Uninitialized storage holds the type's zero value: `0` for integers, `0.0` for floats, `false` for
booleans, the empty string, `nil` for nilable types, and fully zeroed aggregates. Package-level
variables are initialized to their zero value before `main` runs.

### Conversion and assignability

Assignment succeeds without conversion when the types are identical; `any` accepts every value;
`nil` may be assigned to any nilable type; and a struct value may be assigned to an interface it
implements. No other implicit conversion exists: a typed `int` never becomes a `float` on its own.

Explicit conversions use the type name as a function:

```way
n := int(2.9)        # truncates toward zero
f := float(3)        # 3.0
s := string(42)      # "42"
b := bool(0)         # false
```

`string(x)` is defined for every type that has a printable form. `int`, `float`, `bool`, `byte` and
`rune` accept numeric, string and boolean sources where meaningful (see
`compiler/types.Convertible`). Converting an `any` back to a concrete type is not implemented yet;
doing so is a compile error rather than a silent reinterpretation.

## Declarations

### Local variables

```way
count := 3              # type inferred from the initializer
ratio: float = 2.5      # explicit type
```

`:=` requires an initializer and introduces a new name. `name: T = value` declares with an explicit
type.

### Constants

```way
const answer = 42
const greeting: string = "hello"
```

Constants are evaluated at compile time and must be constant expressions. Only the `= value` form is
accepted; there is no `const (` group syntax.

### Package-level variables

```way
counter: int = 0
names: []string = nil
```

A package-level variable is declared with an explicit type and a value. These variables are
registered with the collector as roots, so values reachable only from a global stay alive.

### Functions

```way
func add(a: int, b: int) -> int:
    return a + b

func divmod(a: int, b: int) -> (int, int):
    return a / b, a % b

func greet(name: string, greeting: string = "Hello") -> string:
    return f"{greeting}, {name}!"
```

- Parameters and results are explicitly typed.
- `-> T` declares one result; `-> (A, B)` declares several, returned as a tuple.
- `return` with no expression is only valid in a function with no results.
- Default arguments are allowed on trailing parameters and are filled in at the call site.
- Functions without a result clause produce `void`.

Anonymous functions are expressions. They may capture local variables and parameters of the
functions they are defined in:

```way
double := func(x: int) -> int:
    return x * 2
println(double(21))

func make_counter(start: int) -> func() -> int:
    n := start
    return func() -> int:
        n += 1
        return n

counter := make_counter(10)
println(counter())
println(counter())
```

- Captures are by reference: the closure and the enclosing function share one storage location, so a
  write on either side is visible to both.
- Captured variables are moved to the garbage-collected heap, so a closure keeps working after the
  function that created it has returned.
- A captured variable can be a parameter, a local, or a variable used only by a nested closure
  several levels down.
- A loop variable is one location for the whole loop, so closures created in a loop all see its final
  value.
- A function type `func(P, ...) -> R` names the value type; function values can be stored, passed as
  arguments and returned. Named functions work as values too: `apply(triple, 2)`.
- Method values (`f := p.method`) are not supported.

### Structs and methods

```way
struct Point:
    x: int
    y: int

func (p: Point) sum() -> int:
    return p.x + p.y
```

- Fields are declared one per line as `name: Type`.
- A struct literal names every field: `Point{x: 1, y: 2}`.
- Methods are declared with a named receiver. The receiver is a value parameter.
- Methods participate in interface satisfaction and in normal method calls (`p.sum()`).
- Nested structs are supported as field types and in literals.

### Interfaces

```way
interface Shape:
    area() -> float
```

An interface lists method signatures. Satisfaction is structural: any struct that declares every
method with an identical signature implements the interface, without an explicit `implements`
clause. Assigning a struct to an interface boxes it; calls dispatch through a vtable built at compile
time.

`any` is the fully dynamic type. A value stored in `any` is boxed together with its runtime type
information, which lets printing, comparison and arithmetic work on it:

```way
value: any = 41
println(f"{value} {type(value)}")
```

## Statements

### Conditionals

```way
if x < 0:
    println("negative")
elif x == 0:
    println("zero")
else:
    println("positive")
```

Conditions must be `bool`. `elif` and `else` are optional and chain as expected.

### Loops

```way
for i := 0; i < 10; i++:
    if i % 2 == 0:
        continue
    println(i)

while total > 0:
    total -= 1

for n in range(3):
    print(n)
```

- The three-clause `for` requires an initializer, a condition and a post statement.
- `while` takes a condition only.
- `break` leaves the innermost loop; `continue` starts its next iteration.
- `range(n)` yields `0` through `n-1`; it accepts a single bound.

Iteration with `in` covers slices, arrays, maps, strings and `range`:

```way
xs := [10, 20, 30]
for i, v in xs:
    println(f"{i}:{v}")

stock := {"apple": 10, "pear": 4}
for name, qty in stock:
    println(f"{name}: {qty}")
```

Iterating a slice or array yields index and value; a map yields key and value in unspecified order;
a string yields runes. `range(n)` yields integers.

### Switch

```way
switch total:
    case 0:
        println("zero")
    case 1, 2:
        println("small")
    default:
        println("other")
```

Cases list one or more constant values. The selected branch runs and control leaves the switch; there
is no fallthrough. `default` is optional.

### Defer

`defer call()` schedules a function or method call for when the enclosing function returns. Deferred
calls run in reverse order, and their arguments are evaluated at the `defer` site, not at return.

```way
func main():
    defer println("second")
    defer println("first")
```

Only direct calls are accepted; `defer` of a builtin or an arbitrary expression is rejected.

## Expressions

### Operators

| Category | Operators |
| --- | --- |
| Arithmetic | `+`, `-`, `*`, `/`, `%` |
| Comparison | `==`, `!=`, `<`, `<=`, `>`, `>=` |
| Logical | `&&`, `\|\|`, `!` |
| Unary | `-`, `!` |
| Assignment | `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `++`, `--` |

Integer division truncates toward zero. Operands must be compatible; mixing `int` and `float`
requires an explicit conversion. Dividing or taking the remainder by zero stops the program with a
runtime error that names the file and line. `byte` values order by their unsigned value, so
`byte("255") > byte("1")` is true. Logical operators short-circuit.

### Calls, indexing and fields

```way
n := add(1, 2)
first := xs[0]
area := shape.area()
total := stock["apple"]
```

Indexing is bounds-checked at runtime: an out-of-range index aborts with a runtime error. The error
names the source file and line of the statement that failed. Indexing a string yields a `byte`.

### Literals

```way
p := Point{x: 3, y: 4}
xs := [10, 20, 30]
flags := [true, false]
grid: [2]int = [4, 9]
stock := {"apple": 10, "pear": 4}
nothing: []int = nil
```

A bracketed literal without a size is a slice; with a size it is an array. Map literals list
`key: value` pairs. An empty `{}` is not a valid map literal.

### Slices and `append`

A slice value is a three-word header `{data, len, cap}`; assignment copies the header, not the
elements. `append` takes a slice and one or more values and returns a new header with those values
appended:

```way
xs: []int = nil
xs = append(xs, 1)
xs = append(xs, 2, 3)
println(len(xs))   # 3
```

- The result must be assigned; `append(xs, 1)` on its own leaves `xs` unchanged.
- A nil slice is a valid receiver and grows into a new array.
- When `len` has reached `cap`, the backing array is reallocated with twice the capacity and the
existing elements are copied. Appending never mutates the input header.
- Copies that share a backing array observe appends made in place, but each keeps its own length;
  a reallocation makes the arrays independent.
- Elements are copied by value. A struct, `any` or nested slice element is copied as a whole.
- There is no spread form: `append(xs, ys)` appends `ys` as a single element and is rejected unless
  the element type is itself `[]T`.

### F-strings

```way
name := "world"
println(f"Hello, {name}! {1 + 2}")
```

Interpolations are ordinary expressions and may call functions, index values and do arithmetic. The
result is a `string`. Because the literal itself uses double quotes, an interpolation cannot contain
an unescaped double-quoted string; build such a value in a variable first.

### Errors

```way
func divide(a: int, b: int) -> (int, error):
    if b == 0:
        return 0, error("division by zero")
    return a / b, nil
```

`error("message")` creates an error value; `nil` means absence. Errors are compared against `nil`;
there is no unwrapping, cause chain or stack trace yet.

## Builtins

| Builtin | Signature | Notes |
| --- | --- | --- |
| `print` | `print(value...)` | writes arguments separated by spaces, without a trailing newline |
| `println` | `println(value...)` | writes arguments separated by spaces, with a trailing newline |
| `len` | `len(x) -> int` | byte length of a string, element count of an array, slice or map |
| `range` | `range(n) -> range` | yields `0 .. n-1` |
| `type` | `type(x) -> string` | static type name, or the dynamic type name for `any` and interfaces |
| `error` | `error(msg: string) -> error` | creates an error value |
| `append` | `append(slice, value...) -> slice` | returns a new header with the values appended; grows the backing array when full |

## Standard library

| Package | Function | Signature |
| --- | --- | --- |
| `strings` | `upper` | `(string) -> string` |
| | `lower` | `(string) -> string` |
| | `trim` | `(string) -> string` |
| | `contains` | `(string, string) -> bool` |
| | `has_prefix` | `(string, string) -> bool` |
| | `has_suffix` | `(string, string) -> bool` |
| | `index` | `(string, string) -> int` |
| | `replace` | `(string, string, string) -> string` |
| | `repeat` | `(string, int) -> string` |
| | `parse_int` | `(string) -> (int, error)` |
| | `parse_float` | `(string) -> (float, error)` |
| `math` | `sqrt` | `(float) -> float` |
| | `pow` | `(float, float) -> float` |
| | `floor` | `(float) -> float` |
| | `ceil` | `(float) -> float` |
| | `round` | `(float) -> float` |
| | `abs` | `(float) -> float` |
| | `min` | `(int, int) -> int` |
| | `max` | `(int, int) -> int` |
| `os` | `exit` | `(int)` |
| | `getenv` | `(string) -> string` |
| | `args` | `() -> []string` |
| | `read_file` | `(string) -> (string, error)` |
| | `write_file` | `(string, string) -> error` |
| | `read_line` | `() -> (string, bool)` |
| `time` | `now` | `() -> int` (milliseconds since the Unix epoch) |
| | `sleep` | `(int)` (milliseconds) |

`strings.parse_int(text)` and `strings.parse_float(text)` read one number that fills the whole
trimmed string. That is the same rule `int(text)` and `float(text)` use. A bad string, an empty
string and an int overflow return a zero value plus a non-nil error, so a program can recover from
input it did not expect; `int()` and `float()` stop the program instead:

```way
import "strings"

func main():
    n, err := strings.parse_int("12x")
    if err != nil:
        println(f"not a number: {err}")
        return
    println(n * 2)
```

`os.args()` returns the program arguments after the executable name. `os.getenv` returns the empty
string for an unset variable.

`os.read_file(path)` returns the file's bytes as a string. On failure it returns the empty string and
a non-nil error, so the two-result form is the only one that distinguishes an empty file from a
missing one. `os.write_file(path, data)` writes the string's bytes and returns nil on success or an
error otherwise; it never truncates silently and never aborts the program. `os.read_line()` reads one
line from standard input without the trailing newline, returning `("", false)` at end of input:

```way
import "os"

func main():
    text, err := os.read_file("input.txt")
    if err != nil:
        println(f"could not read input.txt: {err}")
        return
    os.write_file("copy.txt", text)
```

Both functions use binary mode, so bytes round-trip unchanged on every platform, and paths are
passed to the C library unchanged.

See [std/README.md](../std/README.md) for how these are implemented and how to add one.

## Programs and the CLI

A program's entry point is `func main()` with no parameters and no results. `way run file.way`
compiles it to a temporary executable and runs it; `way build file.way` leaves the executable behind.

`way check` runs everything except code generation, which makes it the fastest way to validate syntax
and types. `way fmt` normalizes line endings, trailing whitespace and the final newline, and refuses
files that do not parse.

## Current restrictions

These are rejected or unavailable today:

- Method values (`f := p.method`).
- Type assertions or conversions that narrow `any` to a concrete type.
- Goroutines, channels and any form of concurrency.
- External modules, dependency resolution and multiple source files per program.
- Generic types and functions.
- Map keys other than `string`, `int` and `bool`, and map element deletion.
- `range` with more than one bound.
- `defer` of builtins or arbitrary expressions.
- A syntax-preserving formatter; `way fmt` only normalizes whitespace.
- An assertion library; `way test` uses the program's exit status as the verdict.

When a program uses one of these, the compiler reports an error with a source position. None of them
is silently ignored.
