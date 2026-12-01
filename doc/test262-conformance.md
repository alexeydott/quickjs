# Test262 conformance in the Delphi fork

The fork uses TC39 Test262 revision `91c70759363c46557b694792bf34a2551a7af5ba`,
pinned in the Makefile. On Linux the full runner reported 2 errors across
53,021 tests, with 47 excluded and 680 skipped. Both errors match
`test262_errors.txt`. The same corpus, harness patch and configuration reported
19 errors before the following fixes.

| Area | Cases fixed | Observable behavior |
| --- | ---: | --- |
| Resource management in modules | 3 | A module can export a top-level `using` or `await using` binding. The module keeps the public binding while its evaluation frame disposes the resource. |
| Functions and parameter environments | 5 | Default-parameter closures retain their own `arguments` binding when the body declares `var arguments`. Calls resolved through an eval variable environment use the correct receiver. Dynamic function constructors validate the parameter/body boundary and leave `anonymous` as a display name. Bound functions expose valid native-function source text. |
| Classes | 2 | Class heritage and computed names execute in strict mode even inside a sloppy function. Computed `super[key]` evaluates the key before reading the home object's prototype. |
| Block functions and direct eval | 5 | Legacy block-function declarations use the completed enclosing scopes. Duplicate declarations share one block binding, and the branches of an `if` have separate bindings. Direct eval installs declarations in the variable environment even inside `with` and simple `catch` scopes. |
| Arrow functions | 1 | A concise arrow body inherits the enclosing grammar restriction on `in` in a `for` initializer. |
| Intl | 1 | Numeric Gregorian date formatting takes field order and separators from the locale pattern and respects requested numeric widths. The German default yields `2.1.1970` for 2 January 1970. |

## Two conflicting staging cases

The normative Annex B test checks a function containing a block declaration
named `arguments`. The declaration is callable inside its block. After the
block, the containing function still sees its arguments object. A full run
with the opposite behavior failed this normative test.
[Normative test](https://github.com/tc39/test262/blob/91c70759363c46557b694792bf34a2551a7af5ba/test/annexB/language/function-code/block-decl-func-skip-arguments.js)

Two SpiderMonkey staging tests in the same revision expect the outer binding to
become a function. Both still run and appear in the expected-error file. The
fork preserves the normative behavior.
[Block-scoped arguments](https://github.com/tc39/test262/blob/91c70759363c46557b694792bf34a2551a7af5ba/test/staging/sm/lexical-environment/block-scoped-functions-annex-b-arguments.js) ·
[Direct-eval case](https://github.com/tc39/test262/blob/91c70759363c46557b694792bf34a2551a7af5ba/test/staging/sm/regress/regress-602621.js)

## Reproduce from a fresh engine checkout

```sh
make test2-bootstrap
make -j4 CONFIG_JSX=y CONFIG_DEBUGGER=y CONFIG_STORAGE=y all test
make CONFIG_JSX=y CONFIG_DEBUGGER=y CONFIG_STORAGE=y test2
```

The runner compares failures with `test262_errors.txt` and exits with an error
if a result is new, changed or unexpectedly fixed. Read its `Result` line for
the actual number of failures. Native embedding tests also exercise reading
and executing version 6 bytecode written by the previous fork revision.
