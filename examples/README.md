# Harmony examples

Small, self-contained programs that show the language and standard prelude.
Run any example from the repository root with:

```sh
./build/harmony run examples/<name>.hr
```

| Example | What it shows |
|---|---|
| `hello_world.hr` | The smallest hosted program |
| `formatting.hr` | Output macros, width/precision/hex/debug specs, `#format`, `#write` |
| `fizzbuzz.hr` | Ranges, `if`/`else if`, loops, modulo |
| `shapes.hr` | Enums with payloads and exhaustive `switch` |
| `points.hr` | Structs with `methods`, `&self` / `&mut self`, custom `show` |
| `generics.hr` | Generic functions, bounds, slices, inference |
| `errors.hr` | `Maybe`/`Outcome`, early `else` exits, explicit error reporting |
| `macros.hr` | Scoped macros: `expr`, `code`, packs, hygiene, expansion return |
