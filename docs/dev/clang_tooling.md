# Clang tooling configuration

This document explains every setting in the repository's [`.clang-format`](../../.clang-format) and
[`.clang-tidy`](../../.clang-tidy), and the project's clang-tidy plugin. The configuration implements the
[C++ Coding Standard](cpp_coding_standard.md); the *Reason* column names the rule a setting enforces.

> **Keep in sync.** Change the `.clang-format` and `.clang-tidy` tables with their configuration files.
> The CTest test `docs__07_clang_tooling_doc_matches_configs`
> (`tests/unit/docs/07_clang_tooling_doc_matches_configs.py`) compares their configuration columns,
> including lists and nested settings, in both directions. It does not check explanatory prose or
> the plugin documentation.

## Contents

- [Toolchain](#toolchain)
- [clang-format](#clang-format)
  - [Include categories](#include-categories)
  - [Raw string formats](#raw-string-formats)
- [clang-tidy](#clang-tidy)
  - [Top-level settings](#top-level-settings)
  - [Checks](#checks)
  - [Check options](#check-options)
  - [How identifier naming resolves](#how-identifier-naming-resolves)
  - [Namespace rules](#namespace-rules)
- [Project clang-tidy plugin](#project-clang-tidy-plugin)
- [Rules not enforced by tooling](#rules-not-enforced-by-tooling)

## Toolchain

| Tool | Version | Notes |
|---|---|---|
| `clang-format` | 17 | `clang-format-mp-17` on MacPorts. Older versions reject `InsertBraces` (added in 15). |
| `clang-tidy` | 17 | Run through [`tools/clang_tidy.py`](../../tools/clang_tidy.py) to load the project plugin. Direct CLI calls use `python3 tools/clang_tidy.py`; CLion and `run-clang-tidy.py` launch it directly and require an executable script/launcher. IDEs may bundle a newer clang-tidy (CLion does) with checks 17 lacks; `.clang-tidy` disables those by name where needed (e.g. `-readability-trailing-comma`), and 17 ignores names it does not know. See [manual commands and IDE workflows](clang_commands.md). |
| clang-tidy plugin | built against the same LLVM as `clang-tidy` | [`tools/clang_tidy_plugin/`](../../tools/clang_tidy_plugin/); see [Project clang-tidy plugin](#project-clang-tidy-plugin). |

## clang-format

Every key in `.clang-format`. Nested `BraceWrapping` keys are written `BraceWrapping.<Key>`; they apply because
`BreakBeforeBraces` is `Custom`. Keys marked *no effect here* configure other languages (Java, JavaScript,
Objective-C) and are kept from the Chromium base style. Square brackets in the Value column denote ordered lists.

<!-- table:clang-format -->
| Setting | Value | Effect | Reason |
|---|---|---|---|
| `Language` | `Cpp` | Settings apply to C and C++ sources. | - |
| `AccessModifierOffset` | `-4` | `public:`/`private:` are outdented 4 columns, i.e. flush with the `class` keyword. | C++ Coding Standard, Braces (class example) |
| `AlignAfterOpenBracket` | `Align` | Wrapped call/declaration arguments line up under the first argument after `(`. | Readability of wrapped calls |
| `AlignConsecutiveMacros` | `false` | Values of consecutive `#define`s are not column-aligned. | Avoids whole-block churn when one macro changes |
| `AlignConsecutiveAssignments` | `false` | `=` of consecutive assignments is not column-aligned. | Avoids diff churn |
| `AlignConsecutiveBitFields` | `false` | Bit-field widths are not column-aligned. | Avoids diff churn |
| `AlignConsecutiveDeclarations` | `false` | Names in consecutive declarations are not column-aligned. | Avoids diff churn |
| `AlignEscapedNewlines` | `DontAlign` | Backslashes of multi-line macros stay right after the text, not aligned. | Avoids diff churn |
| `AlignOperands` | `DontAlign` | Operands of wrapped binary expressions are not aligned to the first operand; continuation indent is used. | Simple, stable layout |
| `AlignTrailingComments` | `false` | Trailing `//` comments on consecutive lines are not aligned. | Avoids diff churn |
| `AllowAllArgumentsOnNextLine` | `true` | If a call does not fit, all its arguments may move together to the next line. | Fewer broken lines |
| `AllowAllConstructorInitializersOnNextLine` | `false` | Constructor initializers are not packed onto one next line (deprecated key; superseded by `PackConstructorInitializers`). | One initializer per line |
| `AllowAllParametersOfDeclarationOnNextLine` | `true` | If a declaration does not fit, all parameters may move together to the next line. | Fewer broken lines |
| `AllowShortEnumsOnASingleLine` | `false` | `enum { a, b }` is always expanded, one enumerator per line. | Room for per-enumerator Doxygen |
| `AllowShortBlocksOnASingleLine` | `Empty` | Only empty blocks `{}` may stay on one line. | C++ Coding Standard, Formatting (closing brace on its own line) |
| `AllowShortCaseLabelsOnASingleLine` | `false` | `case x: return y;` is always split. | C++ Coding Standard, Braces (switch example) |
| `AllowShortFunctionsOnASingleLine` | `Inline` | Only functions defined inside a class body, and empty functions, may be single-line. | Compact accessors; free functions always expanded |
| `AllowShortLambdasOnASingleLine` | `All` | Short lambdas may stay on one line. | C++ Coding Standard, Lambdas ("unless lambda is trivial") |
| `AllowShortIfStatementsOnASingleLine` | `Never` | `if (x) y;` is never kept on one line. | C++ Coding Standard, Formatting (braces for all control statements) |
| `AllowShortLoopsOnASingleLine` | `false` | `while (x) y;` is never kept on one line. | C++ Coding Standard, Formatting (braces for all control statements) |
| `AlwaysBreakAfterDefinitionReturnType` | `None` | Return type stays on the same line as a function definition name (deprecated key). | Readability |
| `AlwaysBreakAfterReturnType` | `None` | Return type stays on the same line as the function name. | Readability |
| `AlwaysBreakBeforeMultilineStrings` | `true` | A multi-line string literal starts on a new line. | Keeps string pieces aligned |
| `AlwaysBreakTemplateDeclarations` | `Yes` | `template <...>` always goes on its own line. | Readability of templates |
| `BinPackArguments` | `false` | When call arguments wrap, each goes on its own line. | One argument per line in wrapped calls |
| `BinPackParameters` | `false` | When parameters wrap, each goes on its own line. | One parameter per line in wrapped declarations |
| `BraceWrapping.AfterCaseLabel` | `false` | `case 1: {` keeps the brace on the `case` line. | C++ Coding Standard, Braces |
| `BraceWrapping.AfterClass` | `true` | Opening brace of a class definition goes on its own line. | C++ Coding Standard, Braces (class definitions) |
| `BraceWrapping.AfterControlStatement` | `Never` | `if`/`for`/`while`/`switch` keep `{` on the statement line. | C++ Coding Standard, Braces (control statements) |
| `BraceWrapping.AfterEnum` | `true` | Opening brace of an enum goes on its own line. | Consistent with class/struct |
| `BraceWrapping.AfterFunction` | `true` | Opening brace of a function definition goes on its own line. | C++ Coding Standard, Braces (function definitions) |
| `BraceWrapping.AfterNamespace` | `true` | Opening brace of a namespace goes on its own line. | C++ Coding Standard, Braces (namespaces) |
| `BraceWrapping.AfterObjCDeclaration` | `false` | Objective-C only; no effect on this C++ code base. | - |
| `BraceWrapping.AfterStruct` | `true` | Opening brace of a struct goes on its own line. | Consistent with class |
| `BraceWrapping.AfterUnion` | `true` | Opening brace of a union goes on its own line. | Consistent with class |
| `BraceWrapping.AfterExternBlock` | `true` | Opening brace of `extern "C"` goes on its own line. | Consistent with namespace |
| `BraceWrapping.BeforeCatch` | `true` | `catch` starts on a new line after `}`. | C++ Coding Standard, Formatting (closing brace on its own line) |
| `BraceWrapping.BeforeElse` | `true` | `else` starts on a new line after `}`. | C++ Coding Standard, Formatting (closing brace on its own line) |
| `BraceWrapping.BeforeLambdaBody` | `false` | Lambda body brace stays on the lambda line. | C++ Coding Standard, Lambdas (example) |
| `BraceWrapping.BeforeWhile` | `false` | `} while (x);` keeps `while` on the brace line. | C++ Coding Standard, Braces (do-while) |
| `BraceWrapping.IndentBraces` | `false` | Wrapped braces are not indented. | - |
| `BraceWrapping.SplitEmptyFunction` | `true` | An empty function body is written as `{` and `}` on separate lines. | C++ Coding Standard, Braces |
| `BraceWrapping.SplitEmptyRecord` | `true` | An empty class body is written as `{` and `}` on separate lines. | C++ Coding Standard, Braces |
| `BraceWrapping.SplitEmptyNamespace` | `true` | An empty namespace body is written as `{` and `}` on separate lines. | C++ Coding Standard, Braces |
| `BreakBeforeBinaryOperators` | `NonAssignment` | Wrapped expressions break before binary operators (not before `=`), so the operator starts the next line. | Operator visible at line start |
| `BreakBeforeBraces` | `Custom` | Brace placement comes from the `BraceWrapping` keys above. | Required to use `BraceWrapping` |
| `BreakInheritanceList` | `BeforeComma` | A wrapped base-class list breaks before each comma. | One base per line |
| `BreakBeforeTernaryOperators` | `true` | Wrapped ternaries break before `?` and `:`. | Readability |
| `BreakConstructorInitializersBeforeComma` | `true` | Legacy alias of `BreakConstructorInitializers: BeforeComma`. | - |
| `BreakConstructorInitializers` | `BeforeComma` | Wrapped constructor initializers break before `:` and each comma. | One initializer per line |
| `BreakAfterJavaFieldAnnotations` | `true` | Java only; no effect here. | - |
| `BreakStringLiterals` | `true` | Long string literals may be split to respect the column limit. | Column limit |
| `ColumnLimit` | `120` | Maximum line length. | C++ Coding Standard, Formatting (120 characters) |
| `CommentPragmas` | `^ IWYU pragma:` | Comments matching this regex (IWYU pragmas) are never reflowed. | Tool pragmas stay intact |
| `CompactNamespaces` | `false` | Each nested namespace opens on its own line. | - |
| `ConstructorInitializerAllOnOneLineOrOnePerLine` | `false` | Deprecated key; initializer packing follows `BreakConstructorInitializers`. | - |
| `ConstructorInitializerIndentWidth` | `4` | Indent of wrapped constructor initializers. | 4-space indent |
| `ContinuationIndentWidth` | `4` | Indent of continuation lines. | 4-space indent |
| `Cpp11BracedListStyle` | `true` | Braced lists format like calls: `{1, 2}` without inner spaces. | C++ Coding Standard, Variables (braced initialization) |
| `DeriveLineEnding` | `false` | Line endings are not guessed from the file; `UseCRLF` decides. | LF everywhere |
| `DerivePointerAlignment` | `false` | `*`/`&` placement is not guessed from the file; `PointerAlignment` decides. | Consistent `T* p` |
| `DisableFormat` | `false` | Formatting is enabled. | - |
| `ExperimentalAutoDetectBinPacking` | `false` | No automatic bin-packing detection. | Deterministic output |
| `FixNamespaceComments` | `true` | Adds/fixes `}  // namespace x` closing comments. | Readable namespace ends |
| `ForEachMacros` | [`foreach`, `Q_FOREACH`, `BOOST_FOREACH`] | Macros formatted like a `for` loop. | Qt/Boost loop macros |
| `IncludeBlocks` | `Regroup` | Include groups are merged, sorted and re-split by `IncludeCategories` priority, with a blank line between groups. | C++ Coding Standard, Header Files (include order) |
| `IncludeCategories` | *(block)* | Priority of each include kind; see the include-categories table. | C++ Coding Standard, Header Files (include order) |
| `IncludeIsMainRegex` | `''` | The related header is the one whose stem equals the source file stem (priority 0, first). | C++ Coding Standard, Header Files (related header first) |
| `IncludeIsMainSourceRegex` | `''` | No extra file kinds are treated as main sources. | - |
| `IndentCaseLabels` | `true` | `case`/`default` are indented inside `switch`. | C++ Coding Standard, Braces (switch: labels indented) |
| `IndentCaseBlocks` | `false` | A braced `case` block is not indented a second time. | - |
| `IndentGotoLabels` | `true` | Goto labels are indented with the code. | - |
| `IndentPPDirectives` | `AfterHash` | Nested preprocessor directives are indented after the `#`. | Readable `#if` nesting |
| `IndentExternBlock` | `NoIndent` | Content of `extern "C" { }` is not indented. | C++ Coding Standard, Formatting (reduce indentation) |
| `IndentWidth` | `4` | Indent size. | C++ Coding Standard, Formatting (4 spaces) |
| `IndentWrappedFunctionNames` | `false` | A function name wrapped after its return type is not indented. | - |
| `InsertBraces` | `true` | Adds braces around single-statement `if`/`else`/`for`/`while`/`do` bodies. | C++ Coding Standard, Formatting (braces for all control statements) |
| `InsertTrailingCommas` | `Wrapped` | JavaScript only; no effect here. | - |
| `JavaScriptQuotes` | `Double` | JavaScript only; no effect here. | - |
| `JavaScriptWrapImports` | `true` | JavaScript only; no effect here. | - |
| `KeepEmptyLinesAtTheStartOfBlocks` | `false` | Empty lines right after `{` are removed. | Compact blocks |
| `MacroBlockBegin` | `''` | No macros open a block. | - |
| `MacroBlockEnd` | `''` | No macros close a block. | - |
| `MaxEmptyLinesToKeep` | `1` | At most one consecutive empty line. | Compact code |
| `NamespaceIndentation` | `None` | Namespace content is not indented. | C++ Coding Standard, Formatting (don't indent namespaces) |
| `ObjCBinPackProtocolList` | `Never` | Objective-C only; no effect here. | - |
| `ObjCBlockIndentWidth` | `2` | Objective-C only; no effect here. | - |
| `ObjCBreakBeforeNestedBlockParam` | `true` | Objective-C only; no effect here. | - |
| `ObjCSpaceAfterProperty` | `false` | Objective-C only; no effect here. | - |
| `ObjCSpaceBeforeProtocolList` | `true` | Objective-C only; no effect here. | - |
| `PenaltyBreakAssignment` | `2` | Low cost to break after `=`. | Line-breaking heuristics |
| `PenaltyBreakBeforeFirstCallParameter` | `1` | Low cost to break right after `(`. | Line-breaking heuristics |
| `PenaltyBreakComment` | `300` | Cost to break inside a comment. | Line-breaking heuristics |
| `PenaltyBreakFirstLessLess` | `120` | Cost to break before the first `<<`. | Line-breaking heuristics |
| `PenaltyBreakString` | `1000` | High cost to split a string literal. | Line-breaking heuristics |
| `PenaltyBreakTemplateDeclaration` | `10` | Cost to break after `template<>`. | Line-breaking heuristics |
| `PenaltyExcessCharacter` | `1000000` | Very high cost per character over the column limit: lines practically never exceed it. | C++ Coding Standard, Formatting (120 characters) |
| `PenaltyReturnTypeOnItsOwnLine` | `200` | Cost to put a return type on its own line. | Line-breaking heuristics |
| `PointerAlignment` | `Left` | `T* p`, `T& r`: `*`/`&` attach to the type. | Project convention |
| `RawStringFormats` | *(block)* | Raw strings with delimiters `cpp`/`cc`/`c++` (C++) and `pb`/`proto` (TextProto) are formatted with Google style. | Inherited from the Chromium base style |
| `ReflowComments` | `true` | Over-long comments are re-wrapped. | Column limit |
| `SortIncludes` | `true` | Includes are sorted within each group. | C++ Coding Standard, Header Files |
| `SortUsingDeclarations` | `true` | Consecutive `using` declarations are sorted. | Stable order |
| `SpaceAfterCStyleCast` | `false` | `(int)x`, no space after a C-style cast. | - |
| `SpaceAfterLogicalNot` | `false` | `!x`, no space after `!`. | - |
| `SpaceAfterTemplateKeyword` | `false` | `template<...>`, no space after `template`. | - |
| `SpaceBeforeAssignmentOperators` | `true` | `a = b`, spaces around assignment. | C++ Coding Standard, Formatting (spaces around operators) |
| `SpaceBeforeCpp11BracedList` | `true` | `T x {1}`, space before a braced list. | - |
| `SpaceBeforeCtorInitializerColon` | `true` | Space before the constructor initializer `:`. | - |
| `SpaceBeforeInheritanceColon` | `true` | `class A : B`, space before the inheritance colon. | - |
| `SpaceBeforeParens` | `ControlStatementsExceptForEachMacros` | Space before `(` in control statements (`if (`), not in calls or for-each macros. | C++ Coding Standard, Braces examples |
| `SpaceBeforeRangeBasedForLoopColon` | `true` | `for (auto& x : v)`, space before `:`. | - |
| `SpaceInEmptyBlock` | `false` | `{}`, no space inside an empty block. | - |
| `SpaceInEmptyParentheses` | `false` | `f()`, no space inside empty parentheses. | - |
| `SpacesBeforeTrailingComments` | `2` | Two spaces before a trailing `//` comment. | - |
| `SpacesInAngles` | `false` | `std::vector<int>`, no spaces inside `<>`. | - |
| `SpacesInConditionalStatement` | `false` | `if (x)`, no spaces inside condition parentheses. | - |
| `SpacesInContainerLiterals` | `false` | No spaces inside container literals. | - |
| `SpacesInCStyleCastParentheses` | `false` | `(int)`, no spaces inside cast parentheses. | - |
| `SpacesInParentheses` | `false` | `f(a)`, no spaces inside parentheses. | - |
| `SpacesInSquareBrackets` | `false` | `a[i]`, no spaces inside brackets. | - |
| `SpaceBeforeSquareBrackets` | `false` | `a[i]`, no space before `[`. | - |
| `Standard` | `Auto` | Language standard is detected from the code (project is C++17). | - |
| `StatementMacros` | [`Q_UNUSED`, `QT_REQUIRE_VERSION`] | Macros treated as full statements. | Qt macros |
| `TabWidth` | `8` | Width assumed for existing tab characters. | - |
| `UseCRLF` | `false` | Line endings are LF. | Cross-platform repo |
| `UseTab` | `Never` | Tabs are never written; only spaces. | C++ Coding Standard, Formatting (no tabs) |
| `WhitespaceSensitiveMacros` | [`STRINGIZE`, `PP_STRINGIZE`, `BOOST_PP_STRINGIZE`] | Arguments of these stringizing macros are never reformatted. | Preserves stringized text |

### Include categories

`IncludeBlocks: Regroup` sorts includes into these groups (lowest priority first, blank line between groups).
The related header (`foo.cpp` → `"…/foo.hpp"`) gets priority 0 and always comes first. Includes inside
`#if` blocks are not moved.

<!-- table:clang-format-include-categories -->
| Priority | Regex | Matches |
|---|---|---|
| `1` | `^<c(assert\|ctype\|errno\|fenv\|float\|inttypes\|limits\|locale\|math\|setjmp\|signal\|stdarg\|stddef\|stdint\|stdio\|stdlib\|string\|time\|uchar\|wchar\|wctype)>$` | C library wrappers (`<cstdint>`, `<cassert>`, …) - C system headers |
| `1` | `^<(sys\|arpa\|netinet\|net)/[a-z_0-9]+\.h>$` | POSIX headers (`<sys/stat.h>`, `<netinet/in.h>`) - C system headers |
| `1` | `^<[a-z_0-9]+\.h>$` | Other C system headers (`<unistd.h>`, `<fcntl.h>`) |
| `2` | `^<[a-z_]+>$` | C++ standard library headers (`<string>`, `<vector>`) |
| `3` | `^<.*` | Other libraries' headers (`<boost/asio.hpp>`, `<openssl/ssl.h>`) |
| `4` | `.*` | Project headers (`"url_shortener/..."`) |

Result, as in the standard's example:

```C++
#include "url_shortener/admin/export_routes.hpp"  // related header

#include <cstdint>                                // C system
#include <sys/stat.h>

#include <string>                                 // C++ standard
#include <vector>

#include <boost/asio.hpp>                         // other libraries

#include "url_shortener/core/utils.hpp"           // project
```

### Raw string formats

The order of entries and of each list is significant. `*(none)*` means the
field is absent from that entry.

<!-- table:clang-format-raw-strings -->
| Language | Delimiters | EnclosingFunctions | CanonicalDelimiter | BasedOnStyle |
|---|---|---|---|---|
| `Cpp` | `cc`, `CC`, `cpp`, `Cpp`, `CPP`, `c++`, `C++` | *(none)* | `''` | `google` |
| `TextProto` | `pb`, `PB`, `proto`, `PROTO` | `EqualsProto`, `EquivToProto`, `PARSE_PARTIAL_TEXT_PROTO`, `PARSE_TEST_PROTO`, `PARSE_TEXT_PROTO`, `ParseTextOrDie`, `ParseTextProtoOrDie`, `ParseTestProto`, `ParsePartialTestProto` | `''` | `google` |

## clang-tidy

### Top-level settings

<!-- table:clang-tidy-top -->
| Setting | Value | Effect | Reason |
|---|---|---|---|
| `WarningsAsErrors` | `''` | No check is promoted to an error; all findings are warnings. | Developers decide; no build break |
| `ExtraArgs` | [`-Wmissing-prototypes`] | Compiler flag added to every clang-tidy run: reports a non-`static` free function defined without a previous declaration as `clang-diagnostic-missing-prototypes`. | C++ Coding Standard, Namespaces: with `using namespace X;` an unqualified definition silently creates `::f` instead of `X::f` |

### Checks

The `Checks` list, in order. Later entries override earlier ones: `*` enables everything, `-x` disables,
and a later positive entry re-enables a check inside a disabled group.

<!-- table:clang-tidy-checks -->
| Pattern | Effect | Reason |
|---|---|---|
| `*` | Enables every check clang-tidy knows (including `urlshortener-*` when the plugin is loaded). | Maximum coverage; exceptions below |
| `-google-readability-todo` | Disables: TODO comments must carry a username in Google form. | C++ Coding Standard defines its own TODO format |
| `-altera-*` | Disables FPGA (Intel Altera) performance checks. | Not relevant |
| `-fuchsia-*` | Disables Fuchsia OS style checks. | Conflict with the standard (e.g. default arguments, overloaded operators) |
| `fuchsia-multiple-inheritance` | Re-enables: only interfaces may be inherited multiple times. | C++ Coding Standard, Inheritance (inherit from interfaces) |
| `-llvm-header-guard` | Disables LLVM-style `#ifndef` guard enforcement. | C++ Coding Standard, Header Files (`#pragma once`) |
| `-llvm-include-order` | Disables LLVM include ordering. | Order is owned by `.clang-format` `IncludeCategories` |
| `-llvmlibc-*` | Disables LLVM libc implementation rules. | Not relevant |
| `-misc-non-private-member-variables-in-classes` | Disables: public data members in classes. | Its options do not work; passive structs have public fields by design |
| `-modernize-use-trailing-return-type` | Disables: every function must use `auto f() -> T`. | C++ Coding Standard, Functions (leading return type preferred) |
| `-google-build-using-namespace` | Disables: every `using namespace` is reported. | C++ Coding Standard, Namespaces, rule 4: a using-directive for the paired header's namespace is allowed in `.cpp`; the narrower rule is checked by `urlshortener-using-namespace-paired-header` |
| `-llvm-prefer-static-over-anonymous-namespace` | Disables: anonymous namespaces reported in favour of `static`. | C++ Coding Standard, Namespaces (unnamed namespace allowed) |
| `-modernize-pass-by-value` | Disables: a `const T&` constructor parameter copied into a member must become a by-value parameter with `std::move` (e.g. `AdminAuthEndpoints(…, const AdminConfig& admin) : _admin(admin)`). | `const&` parameters are the project convention; the by-value + `std::move` rewrite is optional, not required |
| `-bugprone-easily-swappable-parameters` | Disables: "N adjacent parameters of similar type are easily swapped by mistake" for functions with neighbouring parameters of the same or convertible types (e.g. `(const std::string& username, const std::string& password)`). | Such signatures are common and legitimate here; wrapping each in a strong type or reordering is not required |
| `-readability-trailing-comma` | Disables: "enum should have a trailing comma" (and the initializer-list form), which requires a trailing comma after the last item of a multi-line enum or braced list and removes it on one line. The check exists only in recent clang-tidy releases (2026, e.g. CLion's bundled clang-tidy); older versions such as 17 ignore the entry. | A trailing comma is optional: the author decides |

### Check options

Every `CheckOptions` entry. Options not listed use the clang-tidy default.

<!-- table:clang-tidy-options -->
| Option | Value | Effect | Reason |
|---|---|---|---|
| `bugprone-argument-comment.StrictMode` | `true` | `/*name=*/` argument comments must match the parameter name exactly: case and leading/trailing underscores are not ignored. | Correct argument comments |
| `bugprone-argument-comment.CommentBoolLiterals` | `true` | Bare `true`/`false` arguments must carry a `/*name=*/` comment. | Readable call sites; nudges towards two-value `enum class` parameters |
| `bugprone-misplaced-widening-cast.CheckImplicitCasts` | `true` | Also reports implicit widening of an already-overflowed narrow result. | C++ Coding Standard, Arithmetic types |
| `bugprone-sizeof-expression.WarnOnSizeOfIntegerExpression` | `true` | Reports `sizeof(integer expression)` such as `sizeof(n * 2)`. | C++ Coding Standard, Arithmetic types (`sizeof(varname)`) |
| `bugprone-suspicious-string-compare.WarnOnLogicalNotComparison` | `true` | Reports `!strcmp(a, b)`. | Explicit `== 0` |
| `readability-simplify-boolean-expr.ChainedConditionalReturn` | `true` | Also simplifies `if/else if` chains that return booleans. | Simple control flow |
| `readability-simplify-boolean-expr.ChainedConditionalAssignment` | `true` | Also simplifies `if/else if` chains that assign booleans. | Simple control flow |
| `readability-uniqueptr-delete-release.PreferResetCall` | `true` | `delete p.release()` is fixed to `p.reset()`. | RAII ownership |
| `cppcoreguidelines-init-variables.MathHeader` | `<cmath>` | Header added when the fix initializes a float with `NAN`. | C++ Coding Standard, Variables (initialize in the declaration) |
| `cppcoreguidelines-narrowing-conversions.PedanticMode` | `true` | Also reports narrowing from integer to floating point. | C++ Coding Standard, Arithmetic types (narrowing conversions) |
| `readability-else-after-return.WarnOnUnfixable` | `true` | Reports `else` after `return` even when no automatic fix is possible. | Reduce nesting |
| `readability-else-after-return.WarnOnConditionVariables` | `true` | Also reports when the `if` declares a condition variable. | Reduce nesting |
| `readability-inconsistent-declaration-parameter-name.Strict` | `true` | Strict mode: parameter-name mismatches between declarations and the definition are reported in cases the default mode tolerates. | Doxygen `@param` stays correct |
| `readability-identifier-length.MinimumParameterNameLength` | `0` | No minimum length for parameter names: the "Parameter name 'ok' is too short, expected at least 3 characters" warning is off (the default minimum is 3, with only `n` exempt). Loop-counter and exception-variable lengths keep their defaults. | Short parameter names such as `ok`, `id`, `os` are clear in context; a length floor adds noise, not readability |
| `readability-identifier-length.MinimumVariableNameLength` | `0` | No minimum length for variable names: the "Variable name 'to' is too short, expected at least 3 characters" warning is off (the default minimum is 3). Loop counters still need 2 characters (`i`/`j`/`k`/`_` exempt) and caught exceptions 2 (`e` exempt). | Short local names such as `to`, `it`, `ec` are clear in a small scope; a length floor adds noise, not readability |
| `readability-qualified-auto.AddConstToQualified` | `true` | `auto*` to a const object is fixed to `const auto*`. | C++ Coding Standard, Const Correctness |
| `readability-redundant-access-specifiers.CheckFirstDeclaration` | `true` | Also reports a redundant *first* access specifier, e.g. `private:` at the top of a `class` (off by default). | Clean class layout |
| `readability-uppercase-literal-suffix.NewSuffixes` | `L;LL;U;UL;ULL;f` | Allowed literal suffixes: uppercase `L`/`LL`/`U`/`UL`/`ULL`, lowercase `f`. | C++ Coding Standard, Variables (`0L`, `0U`, `0ULL`, `0.0f`) |
| `hicpp-uppercase-literal-suffix.NewSuffixes` | `L;LL;U;UL;ULL;f` | Same as `readability-uppercase-literal-suffix` (alias check). | C++ Coding Standard, Variables |
| `cert-dcl16-c.NewSuffixes` | `L;LL;U;UL;ULL;f` | Same as `readability-uppercase-literal-suffix` (alias check). | C++ Coding Standard, Variables |
| `readability-identifier-naming.VariableCase` | `lower_case` | Variables (fallback): `lower_case`, e.g. `local_value` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.LocalVariableCase` | `lower_case` | Local variables: `lower_case`, e.g. `local_value` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.LocalPointerCase` | `lower_case` | Local pointers: `lower_case` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.LocalConstantCase` | `lower_case` | Local constants, including local non-static `constexpr`: `lower_case`, e.g. `constexpr int max_retries` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.LocalConstantPointerCase` | `lower_case` | Local constant pointers: `lower_case` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.StaticVariableCase` | `lower_case` | Static non-const variables: `lower_case` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.ConstantCase` | `lower_case` | Constants (fallback): `lower_case` | C++ Coding Standard, Naming (variables `snake_case`) |
| `readability-identifier-naming.FunctionCase` | `camelBack` | Functions (fallback): `camelBack` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.GlobalFunctionCase` | `camelBack` | Free functions: `camelBack`, e.g. `registerAdminCommands` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.ConstexprFunctionCase` | `camelBack` | `constexpr` functions: `camelBack` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.MethodCase` | `camelBack` | Methods (fallback): `camelBack`, e.g. `requireRead` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.ClassMethodCase` | `camelBack` | Static methods: `camelBack`, e.g. `makeDefault` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.PublicMethodCase` | `camelBack` | Public methods: `camelBack`, e.g. `computeArea` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.ProtectedMethodCase` | `camelBack` | Protected methods: `camelBack` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.PrivateMethodCase` | `camelBack` | Private methods: `camelBack` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.VirtualMethodCase` | `camelBack` | Virtual methods: `camelBack` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.ConstexprMethodCase` | `camelBack` | `constexpr` methods: `camelBack` | C++ Coding Standard, Naming (functions `camelCase`) |
| `readability-identifier-naming.ClassCase` | `CamelCase` | Classes: `CamelCase`, e.g. `CommandRegistry` | C++ Coding Standard, Naming (classes `PascalCase`) |
| `readability-identifier-naming.StructCase` | `CamelCase` | Structs: `CamelCase`, e.g. `AdminRuntimeServices` | C++ Coding Standard, Naming (classes `PascalCase`) |
| `readability-identifier-naming.UnionCase` | `CamelCase` | Unions: `CamelCase` | C++ Coding Standard, Naming (classes `PascalCase`) |
| `readability-identifier-naming.EnumCase` | `CamelCase` | Enum types: `CamelCase`, e.g. `TerminalAuditClaim` | C++ Coding Standard, Naming (classes `PascalCase`) |
| `readability-identifier-naming.NamespaceCase` | `lower_case` | Namespaces: `lower_case`, e.g. `url_shortener` | C++ Coding Standard, Naming (namespaces `snake_case`) |
| `readability-identifier-naming.InlineNamespaceCase` | `lower_case` | Inline namespaces: `lower_case` | C++ Coding Standard, Naming (namespaces `snake_case`) |
| `readability-identifier-naming.GlobalConstantCase` | `lower_case` | Namespace-scope constants (`const`/`constexpr`): `lower_case`, e.g. `k_max_entries` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.GlobalConstantPrefix` | `k_` | Namespace-scope constants (`const`/`constexpr`): required prefix `k_`, e.g. `k_max_entries` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.GlobalConstantIgnoredRegexp` | `^c_[a-z0-9]+(_[a-z0-9]+)*$` | Namespace-scope constants (`const`/`constexpr`): names matching this regex are accepted as is (the `c_` alternative to `k_`) | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.GlobalConstantPointerCase` | `lower_case` | Namespace-scope constant pointers: `lower_case`, e.g. `k_greeting` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.GlobalConstantPointerPrefix` | `k_` | Namespace-scope constant pointers: required prefix `k_`, e.g. `k_greeting` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.GlobalConstantPointerIgnoredRegexp` | `^c_[a-z0-9]+(_[a-z0-9]+)*$` | Namespace-scope constant pointers: names matching this regex are accepted as is (the `c_` alternative to `k_`) | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.StaticConstantCase` | `lower_case` | Static local constants: `lower_case`, e.g. `k_local` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.StaticConstantPrefix` | `k_` | Static local constants: required prefix `k_`, e.g. `k_local` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.StaticConstantIgnoredRegexp` | `^c_[a-z0-9]+(_[a-z0-9]+)*$` | Static local constants: names matching this regex are accepted as is (the `c_` alternative to `k_`) | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.ClassConstantCase` | `lower_case` | Static class constants: `lower_case`, e.g. `k_cap` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.ClassConstantPrefix` | `k_` | Static class constants: required prefix `k_`, e.g. `k_cap` | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.ClassConstantIgnoredRegexp` | `^c_[a-z0-9]+(_[a-z0-9]+)*$` | Static class constants: names matching this regex are accepted as is (the `c_` alternative to `k_`) | C++ Coding Standard, Naming (constants `k_`/`c_` + `snake_case`) |
| `readability-identifier-naming.EnumConstantCase` | `lower_case` | Unscoped enum values: `lower_case`, e.g. `already_written` | C++ Coding Standard, Naming (enum values `snake_case`) |
| `readability-identifier-naming.ScopedEnumConstantCase` | `lower_case` | `enum class` values: `lower_case`, e.g. `TerminalAuditClaim::already_written` | C++ Coding Standard, Naming (enum values `snake_case`) |
| `readability-identifier-naming.GlobalVariableCase` | `CamelCase` | Global variables: `CamelCase`, e.g. `gCounter` | C++ Coding Standard, Naming (global variables `gPascalCase`) |
| `readability-identifier-naming.GlobalVariablePrefix` | `g` | Global variables: required prefix `g`, e.g. `gCounter` | C++ Coding Standard, Naming (global variables `gPascalCase`) |
| `readability-identifier-naming.GlobalPointerCase` | `CamelCase` | Global pointers: `CamelCase`, e.g. `gInstance` | C++ Coding Standard, Naming (global variables `gPascalCase`) |
| `readability-identifier-naming.GlobalPointerPrefix` | `g` | Global pointers: required prefix `g`, e.g. `gInstance` | C++ Coding Standard, Naming (global variables `gPascalCase`) |
| `readability-identifier-naming.MemberCase` | `lower_case` | Data members (fallback): `lower_case` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.PrivateMemberCase` | `lower_case` | Private data members: `lower_case`, e.g. `_size` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.PrivateMemberPrefix` | `_` | Private data members: required prefix `_`, e.g. `_size` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.ProtectedMemberCase` | `lower_case` | Protected data members: `lower_case`, e.g. `_size` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.ProtectedMemberPrefix` | `_` | Protected data members: required prefix `_`, e.g. `_size` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.ConstantMemberCase` | `lower_case` | Const data members: `lower_case`, e.g. `_limit` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.ConstantMemberPrefix` | `_` | Const data members: required prefix `_`, e.g. `_limit` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.PublicMemberCase` | `lower_case` | Public data members / struct fields: `lower_case`, e.g. `field_name` | C++ Coding Standard, Naming (members `_snake_case`; public struct fields plain) |
| `readability-identifier-naming.ParameterCase` | `lower_case` | Function parameters: `lower_case`, e.g. `method` | C++ Coding Standard, Naming (parameters `snake_case`) |
| `readability-identifier-naming.PointerParameterCase` | `lower_case` | Pointer parameters: `lower_case` | C++ Coding Standard, Naming (parameters `snake_case`) |
| `readability-identifier-naming.ConstantParameterCase` | `lower_case` | Const parameters: `lower_case` | C++ Coding Standard, Naming (parameters `snake_case`) |
| `readability-identifier-naming.ConstantPointerParameterCase` | `lower_case` | Const pointer parameters: `lower_case` | C++ Coding Standard, Naming (parameters `snake_case`) |
| `readability-identifier-naming.ParameterPackCase` | `lower_case` | Parameter packs: `lower_case` | C++ Coding Standard, Naming (parameters `snake_case`) |
| `readability-identifier-naming.MacroDefinitionCase` | `UPPER_CASE` | Macros: `UPPER_CASE`, e.g. `MY_MACRO` | Not specified by the standard; project convention |
| `readability-identifier-naming.TemplateParameterCase` | `CamelCase` | Template parameters: `CamelCase`, e.g. `Value` | Not specified by the standard; project convention |
| `readability-identifier-naming.TemplateTemplateParameterCase` | `CamelCase` | Template template parameters: `CamelCase` | Not specified by the standard; project convention |
| `readability-identifier-naming.TypeTemplateParameterCase` | `CamelCase` | Type template parameters: `CamelCase` | Not specified by the standard; project convention |
| `readability-identifier-naming.ValueTemplateParameterCase` | `CamelCase` | Non-type template parameters: `CamelCase` | Not specified by the standard; project convention |
| `readability-identifier-naming.TypeAliasCase` | `lower_case` | `using` type aliases: `lower_case`, e.g. `clock_type` | Not specified by the standard; project convention |
| `readability-identifier-naming.TypedefCase` | `lower_case` | `typedef` names: `lower_case` | Not specified by the standard; project convention |

### How identifier naming resolves

`readability-identifier-naming` gives each identifier exactly one *kind* and applies only that kind's
`Case`/`Prefix`/`IgnoredRegexp`. The most specific configured kind wins, which explains several choices above:

- **`ConstexprVariable` is deliberately not configured.** If it were, every `constexpr` would use it
  regardless of scope. Without it, a `constexpr` variable falls through to the kind for its scope
  (`constexpr` implies `const`): namespace scope → `GlobalConstant` (needs `k_`), static member →
  `ClassConstant` (needs `k_`), static local → `StaticConstant` (needs `k_`), plain local → `LocalConstant`
  (plain `snake_case`).
- **`ConstantMemberPrefix` is set.** A `const` data member resolves to `ConstantMember` before
  `PrivateMember`, so without it `const int _limit` would be reported.
- **`k_` or `c_`.** A kind accepts only one prefix. `k_` is the `Prefix`; `c_` names pass through
  `IgnoredRegexp`, which still requires `snake_case` after `c_`.
- **Parameters** resolve to `ConstantParameter`, `ConstantPointerParameter`, `PointerParameter`,
  `ParameterPack` or `Parameter` depending on the declaration, so each one is set. `const std::string& s`
  is a `Parameter` (the reference itself is not const-qualified).
- **Parameter and variable length** is not limited: `readability-identifier-length.MinimumParameterNameLength`
  and `MinimumVariableNameLength` are `0`, so `ok`, `id` or `to` passes. Loop counters and caught exception
  variables keep that check's defaults: at least 2 characters, with `i`/`j`/`k`/`_` and `e` exempt.

### Namespace rules

How the four namespace rules of the [C++ Coding Standard, Namespaces](cpp_coding_standard.md#namespaces)
are checked. All of them are warnings (`WarningsAsErrors: ''`). Rules 1, 3 and 4 need the project plugin
(see [Project clang-tidy plugin](#project-clang-tidy-plugin)).

| Rule | Enforced by | Reported |
|---|---|---|
| 1. Named `namespace X { }` blocks only in `*.hpp` | `urlshortener-prefer-using-namespace` (plugin) | Every outermost named namespace block in a `.cpp` file, once per block. Not reported: unnamed namespaces, `std` (option `IgnoredNamespaces`). |
| 2. C++17 nested namespace definitions (`namespace a::b { }`) | `modernize-concat-nested-namespaces` (enabled by `*`) | `namespace a { namespace b { } }` in any file; the fix-it rewrites it to `namespace a::b { }`. |
| 3. In `.cpp`, names from other namespaces via using-declarations (`using std::vector;`) | `urlshortener-using-namespace-paired-header` (plugin) | The forbidden alternative: a using-directive for such a namespace. Qualified names written in the code body are checked in review. |
| 4. In `.cpp`, using-directives only for namespaces of the paired header | `urlshortener-using-namespace-paired-header` (plugin) | A `using namespace X;` (any scope) where no header with the `.cpp` file's stem declares `X`. |
| Free functions defined with qualified names under `using namespace X;` | `-Wmissing-prototypes` (`ExtraArgs`) | An unqualified definition that silently creates `::f` instead of `X::f`. |

## Project clang-tidy plugin

Checks that clang-tidy does not provide are implemented in a plugin, built separately from the main
project and loaded with `clang-tidy --load=<plugin>`. A `.clang-tidy` file cannot load plugins, so
[`tools/clang_tidy.py`](../../tools/clang_tidy.py) wraps clang-tidy and passes `--load`; `*` in `Checks`
then enables the plugin checks. Without the plugin they are simply absent and nothing fails.

<!-- table:clang-tidy-plugin -->
| Check | Option | Default | Effect | Reason |
|---|---|---|---|---|
| `urlshortener-prefer-using-namespace` | - | - | Warns on every outermost named `namespace … { }` block in a `.cpp` file, including inline namespaces, once per block; `namespace a::b { }` is reported as `a::b`. Not reported: unnamed namespaces, namespaces in `IgnoredNamespaces`, headers (the translation unit's main file is `.h`/`.hpp`/`.hh`/`.hxx`). **Fix-it**, offered only when the rewrite is meaning-preserving: the head is one C++17 nested name (`namespace a::b`) declared in the paired header, and the block holds only definitions of methods, free functions, function templates and variables declared outside the `.cpp` file, whose leading types still resolve at global scope. The head becomes `using namespace a::b;` (omitted when present), the closing brace and its comment are removed, and free functions and variables get the `a::b::` qualifier. | C++ Coding Standard, Namespaces, rule 1 (namespace blocks only in headers) |
| `urlshortener-prefer-using-namespace` | `IgnoredNamespaces` | `std` | Semicolon-separated outermost namespaces never reported. | Explicit specializations such as `std::hash<T>` must be written inside `namespace std` |
| `urlshortener-using-namespace-paired-header` | - | - | Warns on a using-directive in a `.cpp` file, at any scope, whose namespace is not declared in the paired header. The paired header is any header with the same file stem (`admin_routes.cpp` → `admin_routes.hpp`). A namespace counts as declared when one of its declarations is in that header, so `namespace a::b { }` declares `a` and `a::b`. A `.cpp` file without a paired header (`main.cpp`, tests) may use no using-directive. Implicit directives for unnamed namespaces are ignored. | C++ Coding Standard, Namespaces, rules 3 and 4 (using-declarations for other namespaces; using-directives only for the paired header) |

**Build** (once per machine, and again after a clang-tidy/LLVM upgrade; the plugin only loads into the
clang-tidy of the LLVM version it was built against):

```bash
cmake -S tools/clang_tidy_plugin -B cmake-build-tidy-plugin -G Ninja \
      -DLLVM_CONFIG=/opt/local/libexec/llvm-17/bin/llvm-config
cmake --build cmake-build-tidy-plugin
```

**Run:** use `tools/clang_tidy.py` exactly like `clang-tidy`; with `--fix` it runs a multi-pass fix loop
(see [clang_commands.md](clang_commands.md#1-a-single-file)). Overrides: `URL_SHORTENER_CLANG_TIDY`
(clang-tidy binary), `URL_SHORTENER_TIDY_PLUGIN` (plugin path) and
`URL_SHORTENER_CLANG_APPLY_REPLACEMENTS` (used by `--fix`).

**CLion:** Settings → Languages & Frameworks → C/C++ → Clang-Tidy → *Use external Clang-Tidy* →
`tools/clang_tidy.py`. CLion launches the script directly, so it must be executable and the IDE process
must inherit the matching plugin/tool environment. CLion's bundled clang-tidy cannot load a project plugin
built for another LLVM version. See [manual commands and IDE workflows](clang_commands.md).

**Adding a check:** add the check class and its `registerCheck<…>("urlshortener-…")` line to the plugin,
add its rows (and any `Options.get` options) to the plugin table above, and reference the standard rule.

## Rules not enforced by tooling

These rules of the standard have no clang-format/clang-tidy equivalent and are checked in review:

| Rule | Why no tool |
|---|---|
| Bool names start with `is_`/`has_` | `readability-identifier-naming` cannot select by type |
| Function names start with a verb, class names with a noun | Semantic |
| `snake_case` file names | Not an identifier; the repo uses `.hpp` |
| No `using` declaration/directive inside a `namespace` block in a header | `google-global-names-in-headers` only covers global scope |
| In `.cpp`, names from other namespaces come in by using-declarations rather than qualified names in the code body (Namespaces, rule 3) | A check would have to flag every qualified name; only the using-directive half is checked by the plugin |
| No `#include <iostream>` in library code | No check |
| `TODO [{username} - {date} - {ticket}]` format | No check (`google-readability-todo` is disabled because its format differs) |
