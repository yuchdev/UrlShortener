# UrlShortener C++ Style Guide

Referenced by `cpp-expert` and `testing-expert` (`.claude/agents/`). This is a
starting skeleton, not a finished standard - fill in the project-specific
rules below before relying on it.

## Contents

- **Style** - formatting, naming, namespace structure, and the project's
  C++ standard version (e.g., C++17/20/23) and compiler flag baseline
  (`-Wall -Wextra -Wpedantic` or the MSVC equivalent).
- **Doxygen** - what requires a doc comment (every public class, function,
  template, and non-obvious data member).
- **Ownership conventions** - `std::unique_ptr` vs. `std::shared_ptr` vs.
  non-owning raw pointer/reference; when (if ever) raw `new`/`delete` is
  permitted.
- **Testing** - the test classification scheme `testing-expert` uses when it
  reports coverage/risk deltas (unit vs. mock vs. integration vs. e2e), and
  which test framework (GoogleTest/Catch2) and build system (CMake/CTest)
  the project uses.
- **Build conventions** - any clang-tidy/cppcheck/sanitizer gates CI enforces,
  and the minimum supported compiler/platform matrix.

## Project-specific overrides

Add this project's mandatory rules here: concrete, enforced-by-a-hook-or-CI-gate
rules, not general advice. Each entry should name what enforces it (a CMake
target, a clang-tidy check, a CI gate, a review checklist item) so the rule is
auditable rather than aspirational.

* **HTTP status codes:** Hardcoding HTTP status codes in C++ implementation is
  forbidden. This includes numeric literals (`404`) and intermediate numeric
  constants (`k_status_not_found`). Use `boost::beast::http::status`
  enumerators directly. When an existing interface or persisted value requires
  a number, convert at the point of use with
  `url_shortener::toUnsigned(boost::beast::http::status)` or
  `url_shortener::toInt(boost::beast::http::status)` from
  `url_shortener/core/http_status.hpp`. Add a `static_cast` only to narrow the
  result further, for example to `uint16_t`. Check status classes with
  `boost::beast::http::to_status_class` instead of numeric ranges. Numeric
  codes remain appropriate in protocol examples, documentation, SQL text, and
  tests that independently verify wire behavior. Enforced during code review.

## This document design

### Purpose

This document establishes a set of coding standards for C++ code in the _____ project, for assuring, improving and maintaining the quality of the C++ code. 

### Scope

Intuitively, then smaller the scope of the document, the more likely it is to be read and followed. Even it's tempting to describe any possible issue related to C++ code, this is impossible. After all, there are huge books on C++ language and applications design, and it's not practical to repeat them here. Also, many approaches are matter of a personal taste, and it's not practical to describe them either.

Instead, this document describes the coding standards that are not covered by the language itself, including small hints on more high-level issues like design and architecture.

Simple rules applied in order to maintain strictly practical purpose of the document:

* everything that could be obvious from the C++ code better be shown in the code
* everything that requires external knowledge should have a link to avoid long search
* short facts, hints, and tips better to be copied in the document itself

### Future changes

Whoever make changes to this document in the future, 
try not to be trivial - developers know a lot about abstract things like SOLID, DRY, YAGNI, but it's usually hard to immediately apply them as well-defined output. 
Everything we are talking about in this document should be easily explained and easily applied.

If any rule has been considered impractical, it should be removed from the document. If any rule has been considered too strict, it should be relaxed. If any rule has been considered too vague, it should be clarified.

<div style="page-break-after: always;"></div>

## Code Style

### Formatting

Since the project is cross-platform and allows multiple editors to be used, a consistent coding style makes immense difference. The following rules are applied to the C++ code: 

Here we provide only the most basic rules, leaving more specific consideration to further sections of this document. 

* Use 4 spaces for indentation. Do not use tabs, you should set your editor to emit spaces when you hit the tab key:
  * VSCode: `"editor.insertSpaces": true`
  * Visual Studio: `Tools > Options > Text Editor > C/C++ > Tabs`
  * CLion: `Settings > Editor > Code Style > C/C++ > Tabs and Indents > Tab policy`
* Restrictions the line length with 120 characters. Known before restriction is 80 characters is too small for modern screens
* Use curly braces for all control statements, even single-line statements
* Place the closing curly brace of a block on its own line
* Use spaces around operators and after commas
* Reduce indentation wherever possible. To facilitate this and avoid some insanely deep nesting on occasion, don’t indent namespaces.

### Braces

* With `if`, `else`, `for`, `while` statements open braces should be on the same line as the statement, and the closing brace should be on its own line
```C++
if (condition) {
    // ...
}
```

* With `do`-`while` statement, the braces should be on the same line as the statement
```C++
do {
    // ...
} while (condition);
```

* With `switch` statements, the open brace should be on the same line as the `switch`, and the `case` and `default` labels should be indented in the `switch` block
```C++
switch (condition) {
case 1:
    // ...
    break;
}
```

* With function definitions, the open brace should be on its own line
```C++
void Foo() 
{
    // ...
}
```

* With `class` definitions, the open brace should be on its own line
```C++
class Foo 
{
public:
    // ...
};
```

* With namespaces, the open brace should be on its own line
```C++
namespace Foo 
{
    // ...
}
```

### Mechanical Formatting

Using `clang-tidy` and `clang-format` in automated mode can help to save time and effort, as developers do not need to manually reformat code or check for issues - this can allow developers to focus on more important tasks, such as fixing bugs.

Overall, every aspect of code formatting that could be automated should be automated. All modern IDEs support `clang-tidy` and `clang-format` integration, and these tools can be run in automated mode as part of the build process.

* In VSCode, you can install the "Clang-Format" extension to enable clang-format support. Once installed, you can use the "Format Document", "Format Selection" commands in the editor context menu or the command palette, or assign a keyboard shortcut to the `clang-format: Format Document` command. You can also enable format-on-save by setting the `editor.formatOnSave` setting to `true`
* In Visual Studio, `clang-format` support is provided by the "ClangFormat" extension, which can be installed from the Visual Studio Marketplace. Just like in VSCode, you can use the "Format Document", "Format Selection" commands in the editor context menu or the command palette, or assign a format-on-save.
* In CLion, `clang-format` is integrated into the editor and is available by default. You can use the "Code -> Reformat Code" command in the main menu or the "Reformat Code" action in the editor context menu to format your code.

In all of these IDEs, you can customize the formatting style used by clang-format by creating a `.clang-format` configuration file in your project directory or by specifying the style in the IDE settings. All IDEs support instant preview of the formatting changes that will be applied to your code.

The project's `.clang-format` and `.clang-tidy`, and the project clang-tidy plugin, are explained setting by setting in [Clang tooling configuration](clang_tooling.md), which also lists the rules of this standard that no tool enforces.

### Naming

#### Code Convention
* Use `snake_case` for variable names
* Use `camelCase` for function names
* Use `PascalCase` for class names
* Use `snake_case` for namespaces
* Use `snake_case.h` for file names
* Use `snake_case` with a `k_` or `c_` prefix for static, global and class constants (`const` or `constexpr`), e.g. `k_max_entries`; local non-static `constexpr` and `const` variables are plain `snake_case`
* Use `gPascalCase` for global variables
* Use `_snake_case` for member variables (it has a benefit when using with autocomplete, typing `_` will instantly show all member variables)
* Use `snake_case` for enum values, the same as variables, e.g. `TerminalAuditClaim::already_written`
* Use `snake_case` for function parameters

#### Naming Rules
* Be consistent: Choose names that are consistent with the naming conventions used in the rest of your code
* start bool variables with `is_` or `has_`
* start function names with a verb
* start class names with a noun
* start static, global and class constants with `k_` or `c_`
* start global variables with `g`
* start member variables with `_`
* It's okay to use prefixes or suffixes to differentiate types, if it improves readability
* Avoid any logical operation in the name of the variable: `doOneThingAndAnother` is a bad name and bad design
* Double underscore `__` is reserved for compiler and standard library

## Code Organization

### Libraries

* Use well-declared APIs in header files of your static and dynamic libraries
* Keep implementation details private
* Provide as stable API as possible: do not change API in minor or patch releases
* Consider passing settings to the library via a struct instead of a list of parameters in order to avoid breaking changes in the future
* It's important to test the library thoroughly to ensure that it is reliable and works as intended. This involves writing unit tests and integration tests and consider them a part of the implementation
* Make sure exceptions are handled properly and do not leak outside the dynamic library
* In a cross-language C/C++ library, catch all exceptions and return an error code instead of rethrowing

### Namespaces

Namespaces provide a method for preventing name conflicts in large programs, and in the same time they allow to organize code into logical groups.

* With few exceptions, place classes and functions in a namespace
* Do not use a class simply to group static members, use a namespace and functions instead
* Namespaces should have unique names based on the project name
* C++11 inline namespaces can be particularly confusing because names aren't actually restricted to the namespace where they are declared. Avoid them if possible

The following four rules are mandatory. Each one is reported as a clang-tidy warning, see [Clang tooling, Namespace rules](clang_tooling.md#namespace-rules). A deliberate exception needs a `// NOLINT(<check>)` comment with a reason on the reported line.

1. **Namespace blocks only in headers.** A named `namespace X { ... }` block may appear only in a `*.hpp` file. In a `*.cpp` file, do not open a named namespace: write the definitions with qualified names (rules 3-4 and the bullets below). Exceptions are unnamed namespaces for file-local code and `namespace std { ... }` for explicit specializations such as `std::hash<T>`. Enforced by `urlshortener-prefer-using-namespace` (project plugin).
2. **C++17 nested namespace definitions.** Write `namespace url_shortener::admin { ... }`, never `namespace url_shortener { namespace admin { ... } }`. Enforced by `modernize-concat-nested-namespaces`.
3. **Using-declarations for other namespaces.** In a `*.cpp` file, bring in each name from any namespace not declared in the paired header with a using-declaration at the top of the file, e.g. `using std::vector;`. A using-directive for such a namespace (`using namespace std;`, `using namespace ftxui;`) is not allowed, in any scope.
4. **Using-directives only for the paired header.** A using-directive in a `*.cpp` file may name only a namespace declared in the paired header, which is the header with the same file stem (`admin_routes.cpp` → `admin_routes.hpp`), e.g. `using namespace url_shortener::admin;`. A namespace counts as declared there when the header opens it: `namespace url_shortener::admin { }` declares both `url_shortener` and `url_shortener::admin`. A `*.cpp` file without a paired header (`main.cpp`, tests) uses no using-directive at all. Rules 3 and 4 are enforced by `urlshortener-using-namespace-paired-header` (project plugin). It reports the forbidden directive; replacing qualified names written in the code body with using-declarations is checked in review.

The plugin lives in `tools/clang_tidy_plugin/`; run clang-tidy through `tools/clang_tidy.py` to load it.

* With `using namespace X;` for the paired header's namespace, define **methods** with the class qualifier (`int Widget::area() const`), and define **free functions** with the fully qualified name (`bool url_shortener::admin::isMutatingMethod(...)`). An unqualified free-function definition does not define the declared function: it silently declares a *new* function in the global namespace, and the build fails only at link time. A qualified definition also turns any signature mismatch with the header into a compile error instead of a silent overload. Enforced by `-Wmissing-prototypes` in `.clang-tidy` (`ExtraArgs`)
* Namespace aliases (`namespace http = boost::beast::http;`) are not namespace blocks and are allowed in `*.cpp` files
* Never use `using` declarations or directives at namespace scope in header files (`*.h`, `*.hpp`): every file that includes the header inherits them. Type aliases (`using Name = Type;`) and class-member using-declarations (inheriting constructors `using Base::Base;`, `using Base::method;`) are not affected. Enforced at global scope by the `google-global-names-in-headers` clang-tidy check; a `using` inside a `namespace` block in a header is caught only in review

Examples:

```C++
// @file: export_routes.hpp
namespace url_shortener::admin  // rule 2: one C++17 nested namespace definition
{
class ExportRoutes
{
public:
    std::string describe() const;  // headers qualify names, no using
};

bool isMutatingMethod(boost::beast::http::verb method);
}  // namespace url_shortener::admin
```

```C++
// @file: export_routes.cpp
#include "url_shortener/admin/export_routes.hpp"

#include <string>
#include <vector>

using namespace url_shortener::admin;  // rule 4: declared in the paired header
using std::string;                     // rule 3: names from other namespaces
using std::vector;

namespace
{
// File-local helper: an unnamed namespace is allowed
vector<string> splitPath(const string& path);
}  // namespace

// Method: the class qualifier is enough
string ExportRoutes::describe() const
{
    // ...
}

// Free function: fully qualified, or it would define ::isMutatingMethod
bool url_shortener::admin::isMutatingMethod(boost::beast::http::verb method)
{
    // ...
}
```

```C++
// Not allowed in a .cpp file:
namespace url_shortener::admin  // rule 1: namespace block outside a header
{
}
using namespace std;            // rules 3-4: std is not declared in the paired header

// Not allowed in a header:
namespace url_shortener { namespace admin {  // rule 2: use url_shortener::admin
using std::string;                           // no using at namespace scope in headers
} }
```

* When definitions in a `.cpp` file do not need to be referenced outside that file, give them internal linkage by placing them in an unnamed namespace or declaring them static

Example:

```C++
namespace {
void UltimateAnswer() {
  return 42;
}
}  // namespace
```

### Header Files

Correct use of header files can make a huge difference not only to the readability, but also size and compilation time of your code.

* All header files should be self-contained. There should not be special conditions or other headers order requirements for a header to work correctly
* Use inclusion guards in the form of `#pragma once` in header files. This directive is being supported in all modern compilers and is more readable than the traditional `#ifdef` guards
* Use forward declarations whenever possible. If you have types that are used as pointers, references, or **function parameters**, you can use forward declarations instead of including the corresponding header
* The only exception to using forward declarations are entities defined in another project
* Do not rely on transitive inclusions. Prefer including dependencies in `*.cpp` rather than `*.h` files
* Include headers in the `*.cpp` file in following order:
  * related header
  * C system headers
  * C++ standard headers
  * other libraries' headers
  * your project headers
  * any conditional includes
* With the such ordering, the header does not interfere with the standard C/C++ and other libraries' headers. And in the same time, if the related header omits any necessary includes, the build will break, indicating the dependency problem 

Example:

```C++
// @file: my_class.cpp 
#include <mylibrary/my_class.h>

#include <cstddef>
#include <cassert>

#include <algorithm>
#include <string>

#include <opencv/cv.h>
#include <boost/algorithm/string.hpp>

#include <mylibrary/other_class.h>

#if defined(_WIN32)
#include <windows.h>
#endif
```

* The use of `#include <iostream>` in library files injects a static constructor into every translation unit, and hereby should be forbidden
* TODO: header files of cross-platform solutions
* TODO: precompiled headers

Example:

```C++
namespace {
void UltimateAnswer() {
  return 42;
}
}  // namespace
```

<div style="page-break-after: always;"></div>

## C++ Language Features

### Classes

#### Classes and Structs

* Use a struct only for passive objects that carry data; everything that has behavior is a class
* Prefer to use a struct instead of a pair or a tuple whenever the elements can have meaningful names. Pairs and tuples may be appropriate in templated code where there are not specific meanings for the elements of the pair or tuple
* In the class place the `public` section first, followed by `protected`, then `private`. It is a common convention allowing make a quick overview of the class interface
* Within each section, prefer grouping similar kinds of declarations together, and prefer the following order:

1. Types (including typedef, using, and nested structs and classes)
2. Constants
3. Constructors, destructor and assignment operators
4. All public methods
5. All protected methods
6. All private methods
7. Data members

#### Const Correctness

* Use the `const` keyword for establishing method contracts
* There are two types of constancy: binary constancy and logical constancy. 
  * For example, of the class contains a pointer to a buffer, the pointer itself is byte-level constant, but the buffer itself is not, and it can be modified in a `const` method without compilation errors. Monitoring such a constancy is a responsibility of the developer
  * Just the opposite case, class may contain strictly temporary data, like a cache, and changing it does not affect logical constancy of the class. Such data should be marked as `mutable` to be allowed to change in the `const` methods
* Provide two versions of a method: a const version and a non-const version. The non-const version should call the const version. This allows the const version to be used when a const object is available
* Especially const could be meaningful in the API declaration. This provides consistent, compiler-verified documentation of what objects an operation can mutate.

#### Establishing contract

* Use the `inline` keyword for small methods that are called frequently. However, member function defined in a class definition is implicitly inline, so don’t put the `inline` keyword in this case
* Use the `explicit` keyword for single-argument constructors to prevent unintended type conversions
* Use the `override` keyword to indicate that a function is intended to override a virtual function in a base class
* A class's public API must make clear whether the class is copyable, move-only, or neither copyable nor movable. 
* If a class is neither copyable nor movable, it should be marked `final` to prevent slicing

Example:

```C++
// This class is not copyable, but movable
class MyClass {
public:
    MyClass() = default;
    ~MyClass() = default;
    MyClass(const MyClass&) = delete;
    MyClass& operator=(const MyClass&) = delete;
    MyClass(MyClass&&){ /* ... */ }
    MyClass& operator=(MyClass&&){ /* ... */ }
};
```

#### Inheritance

* Prefer composition to inheritance when possible:
  * Inheritance considered stronger relationships than composition, and it is more difficult to decompose a class that uses inheritance
  * Class inheritance can lead to a violation of the Single Responsibility Principle, which states that a class should have only one reason to change
  * Class composition is more flexible than inheritance because it allows you to change the behavior of a class at runtime by adding or removing objects
  * While inheritance allows you to reuse code by creating a subclass that inherits from a superclass, class composition allows you to reuse code by creating a class that collaborates with other classes
* Always prefer composition to private inheritance
* Use inheritance from interfaces to allow polymorphic behavior and establish a contract

### Operators

* Define overloaded operators only if their meaning is obvious, unsurprising, and consistent with the corresponding built-in operators
* All conversions should be declared `explicit`
* Implement non-modifying binary operators as non-member functions in the same namespace as the class (can be implemented within the class as well)

### Functions

#### Input and Output

* Prefer to return by value or, failing that, return by reference
* Use move semantics to return objects that are expensive to copy
* Avoid returning a pointer unless it can be null
* Some APIs and libraries use return of status code, and the actual result is passed as a pointer to a parameter. This is generally worse practice than returning a result, because it worsens readability and almost always provides worse performance
* Default arguments are generally allowed, but with considerations
  * Default parameters are re-evaluated at each call site, which can bloat the generated code
  * on non-virtual functions when the default is guaranteed to always have the same value
  * Default arguments don't work properly on virtual functions, since there's no place to store such default value neither in RTTI nor in the vtable
  * Function pointers are confusing in the presence of default arguments, since the function signature often doesn't match the call signature
* For functions that have several configuration options, consider defining a single class or struct to hold all the options
* In most cases, classic leading return type syntax works just fine.  Use trailing return types only where using the ordinary syntax would be too verbose or make the function declaration illegible

Example:

```C++
// Do not use:
template <typename T>
typename std::enable_if<std::is_integral<T>::value, T>::type Add(T a, T b) 
{
  return a + b;
}

// Use instead:
template <typename T>
auto Add(T a, T b) -> typename std::enable_if<std::is_integral<T>::value, T>::type 
{
  return a + b;
}
```

#### Function Scope
* Prefer small and focused functions. Never use function of `oneAndAnother()` style
* However, there should be no hard limit is placed on functions length, apply common sense on a case-by-case basis

#### Function Overloading
* Overloading can make code more intuitive by allowing an identically-named function to take different arguments. It may be necessary for templatized code, and it can be convenient for Visitors
* If a function is overloaded by the argument types alone, it may interfere with implicit conversions and complex C++ matching rules
* Overload a function only when there are no semantic differences between variants

Example:

```C++
// Do not use:
void DoSomething(const std::string& s);
void DoSomething(const char* s);

// Use instead:
void DoSomething(const string_view& s);
```

### Lambdas
* Format lambdas as if they were regular functions, unless lambda is trivial
Example:
    
```C++
auto f = [](int x) -> int { 
    return x + 1; 
};
```
* Don't capture more than you need

### Execution Flow

* Use ranged `for` loops when possible
* Use preincrement (`++i`) instead of postincrement (`i++`) when possible
* Avoid complex execution flow, since cycles and conditionals disable many compiler optimizations
* Prefer the standard library features to other libraries and to handcrafted code
Example:
    
```C++
// Do not use:
int max = v.size();   // bad: verbose, purpose unstated
double sum = 0.0;
for (int i = 0; i < max; ++i) {
    sum = sum + v[i];
}

// Use instead:
double sum = std::accumulate(v.begin(), v.end(), 0.0);
```

### Variables

#### Declaration

* C++ allows you to declare variables anywhere in a function. Place a function's variables in the narrowest scope possible, and initialize variables in the declaration
* Class members should be initialized just like other variables, in the declaration (C++11 feature)
* Keep scopes as small as possible to minimize resource retention and avoid accidental misuse of value
* Variables needed for `if`, `while` and `for` statements should normally be declared within those statements
* Objects with `static` storage duration should be trivially destructible wherever possible, otherwise dependencies on destruction can easily lead to hard-to-find bugs
* If you need a global string, use `const char*` or `constexpr string_view`
* Use `constexpr` to define true constants or to ensure compile-time initialization
* Use `nullptr` for initializing pointers, and `\0` for chars
* Replace large or complex nested expressions with named variables. They don't cost any extra memory, but they make the code more readable
* Do not use "magic numbers" in code, it's hard for reader to understand what they mean. Use `constexpr` or `const` instead
* Use C++11 braced initialization syntax for initializing objects and aggregates
  * It is useful for initializing containers
  * It helps you to avoid narrowing conversions of integer and floating-point types, which lead to information loss and undefined conversion results
* Always add type-specifying literals to the right of the variable value
Example
    
```C++
// Integer literals
int x = 0; // OK
long y = 0L;
unsigned int z = 0U;
unsigned long long w = 0ULL;

// Floating-point literals
double d = 0.0; // OK
float f = 0.0f;
long double ld = 0.0L;
```

#### Arithmetic types

* Use `int` for integers, unless you have a specific reason not to
* Even C++ does not define the size of `int`, it is generally 32 bits. Very few systems have 64-bit `int` by default
* Use `size_t` for sizes of objects, unless you have a specific reason not to
* For integers, we know can be "big", use `int64_t`
* Avoid unsigned integers in any arithmetic expressions, it may interfere with the type promotion rules, e.g. `unsigned int` + `int` = `unsigned int`
* Unsigned integers are good for bit manipulation, and representing anything related to size and memory
* Specifically distinguish promoting and narrowing conversions. The latter is a lossy conversion, and may break the logic whatsoever
Example:
    
```C++
// Do not use:
// 1. Unsigned integer overflow is undefined behavior
int x = 1;
unsigned int y = 2;
auto z = x + y; // z is unsigned int

// 2. Lossy conversion
double x = calculate();
float y = x; // lost precision

// 3. Narrowing conversion
int64_t x = BIG_NUMBER;
int y = x; // y is undefined

// The correct way:ODO
int x{y};
```

* Use `sizeof(varname)` rather than `sizeof(type)` when you take the size of a particular variable. `sizeof(varname)` will update appropriately if someone changes the variable type

#### Automatic type deduction
* Use type deduction with `auto` only if it makes the code clearer to readers or if it makes the code safer
Example:
    
```C++
// Do not use auto
auto x = 1; // x is int, while other type may be expected
auto z = returnSomeValue(); // z is unknown type for reader

// Use auto with iterators, which are a bit lengthy
auto it1 = std::find(...); 
auto it2 = std::begin(...);

// x is known type deduced from template
auto x = templateFunction(...);
```
* The convenience of `auto` makes it easy to forget that its default behavior is a copy. Use `auto&` to avoid unnecessary copies
Example:

```C++
// Do not use:
for (auto Val : Container) {
    // ...
}

// Use instead:
for (auto& Val : Container) {
    // ...
}
```

#### Casting

* Use C++-style casts like `static_cast<float>(double_value)`, or brace initialization for conversion of arithmetic types like `int64_t y = int64_t{1}`
* The problem with C casts is the ambiguity of the operation; sometimes you are doing a conversion, sometimes you are doing a reinterpretation, or combination of both

Example:

```C++
// Conversion
int x = (int) 3.14;
// Representation
int y = (int) &x;
```

* Do not use cast formats like `(int)x` unless the cast is to `void`
* Prefer brace initialization to convert arithmetic types, e.g. `int64_t{x}`. This is the safest approach because code will not compile if conversion can result in information loss
* `static_cast` as the equivalent of a C-style cast that does value conversion, when you need to explicitly up-cast a pointer from a class to its superclass
* `reinterpret_cast` is the equivalent of a C-style cast that does not do value conversion, for unsafe conversions of pointer types to access the raw bits of an object

### Macros

Avoid C-style macros whatsoever. Macros are not typesafe and are not scoped, they are impossible to debug and can lead to hard-to-find bugs

The problems introduced by macros are especially severe when they are used to define pieces of a C++ API. Every error message from the compiler when developers incorrectly use that interface now must explain how the macros formed the interface. Refactoring and analysis tools have a dramatically harder time updating the interface. Macros are redefined without any warning.

* Do not define macros in headers
* `#define` macros right before you use them, and `#undef` them right after
* Prefer not using `##` to concatenate function/class/variable names

#### Cases when macros are useful
* `#if` and `#ifdef` to conditionally compile code
* `#pragma` to control compiler behavior
* Switch between C and C++ code in a header file using `extern "C"` and `__cplusplus`
* Provide information about the current file and line number: `__FILE__` and `__LINE__`
* Provide information about the date and time of compilation: `__DATE__` and `__TIME__`
* Provide information about the current function name: `__func__`
* Provide information about the current function signature: `__FUNCSIG__` (MSVC) and `__PRETTY_FUNCTION__` (GCC/Clang)

<div style="page-break-after: always;"></div>

## Concurrency

NOTE: This section is not finished yet

### General considerations

* Assume that your code will run as part of a multithreaded program
* Minimize explicit share of data between threads. Ideally, each thread should have its own copy of data, it will allow to relax CPU cache coherency requirements completely
* Don't try to use `volatile` for synchronization. It is not a synchronization mechanism, but a compiler hint
* Whenever feasible use tools to validate your concurrent code, e.g. [ThreadSanitizer](https://clang.llvm.org/docs/ThreadSanitizer.html) ar [Valgrind](https://valgrind.org/info/tools.html)
* Synchronization tools are not free. They usually invoke system calls and may have a significant performance impact. Sometimes active waiting is a better option than synchronization
* Whenever possible use `std::atomic` for synchronization. It is much faster and easier to use
* Prefer lock-free to lock-based algorithms (synchronization using CPU instructions rather than system calls). By this point they are implemented, tested and wrapped into convenient libraries, e.g. [boost::lockfree](https://www.boost.org/doc/libs/1_72_0/doc/html/lockfree.html)

<div style="page-break-after: always;"></div>

## Error handling

### Exceptions

* Use exceptions only for exceptional/error conditions, never put them in the normal flow of execution
* In a large project, inherit from a common exception class
* Exception is the only way to return an error situation from a constructor
* If an exception escapes from a function marked `noexcept`, the program crashes via `std::terminate`. Specify `noexcept` when it is useful and correct:
    * Destructor should be marked `noexcept`
    * Specifying noexcept on a function can trigger compiler optimizations in environments where exceptions are enabled, therefore it's useful for performance-critical code
    * In a templated code, `noexcept` can be specified conditionally, based on the template parameter
      Example:

```C++
template <typename T>
void DoSomething(T t) noexcept(std::is_nothrow_move_constructible<T>::value)
{
    // ...  
}
```
* Don't use exceptions when C++ control structures are sufficient
* Use the RAII principle to manage resources, then exceptions will trigger the destructor to release the resource
* There's a temptation to say it's possible to release some resources in controlled `catch` section, but it's not a good idea. IWe can't make any assumptions, on what stage of instruction exception occurred, and what resources were already initialized
* Don't add too many consecutive or nested `catch` blocks, as it affects the performance
* Some exceptions are just does not mean to be caught, they should not to inherit from `std::exception` (e.g. `boost::thread::tread_interrupted`)
* In general, `catch(...)` handler is undesirable for the following reasons:
    * it is impossible to retrieve a particular error message without re-throwing
    * depending on compilation options, it may catch SEH exceptions, which should not be caught
    * it may catch exceptions that shouldn't be caught by user code e.g. `boost::tread_interrupted`, which is intentionally not a descendant of `std::exception`
* Exceptions put special requirements on C++ templates. In particular, we cannot be sure that a passed type T does not throw exceptions, especially during construction, copying, passing or returning by value. There can be several general recommendations, none of those is perfect:
    * passing type T only by pointers or references
    * suppressing all exceptions in `catch(...)` section
    * catching all exceptions, and wrapping in your own exception type
    * using shared_pth nothrow
    * exception transparency in templates; rethrowing everything by `throw`
* There are cases when application crash is preferred situation, e.g. when the application is in an inconsistent state and cannot continue, and such problem be caught before the release

#### Structured Exceptions

* The SEH mechanism is not portable from the Windows platform and does not call destructors while the stack unwinding
* `catch(...)` handles all SE unconditionally
* It is possible to translate SE into C++ exception by setting `_set_se_translator()`. The program must be compiled with `/EHa`

### Runtime assertions

* Use `assert` to check any precondition or invariant while entering a function, and postcondition before leaving it
* Use `&&` to give a message to the assertion: `assert(x > 0 && "x must be positive")`
* Do not use `assert` for conditions that may vary at runtime

### Error messages
* Clear diagnostic messages are important to help users identify and fix issues in their inputs
* Use sufficient description in English that gives the understanding what went wrong
* For internal use, include the file name and line number in the error message using the `__FILE__` and `__LINE__` macros
  Example:

```C++
throw std::runtime_error(fmt::format("Failed to open file {} at line {}", __FILE__, __LINE__));
```

* For user-facing messages, use the `fmt` library to format the message

<div style="page-break-after: always;"></div>

### Logging

#### Logging Best Practices

* Logging is a powerful tool for debugging and monitoring, but like every tool it should be properly used not to trace obvious things and to avoid flooding the log with useless information

Bad example:
```C++
logger.INFO("User clicked button");
```
Better example:
```C++
logger.info("User clicked 'Submit' button in form submission process");
```

* Avoid logging sensitive information: Sensitive information, such as passwords or personal data, should not be logged. This is important for security and privacy reasons

* Bad example:
```C++
logger.info("User '{username}' logged in with password '{password}'", username, password);
```
Better example:
```C++
logger.info("User '{username}' logged in", username);
```

* Avoid logging too much information: Logging too much information can make it difficult to find the relevant log messages and may impact the performance of the system
* Create a standard schema for your log messages, e.g. `[<timestamp>] [<log level>] [<module>] [<thread ID>] <message>`:
```C++
[2022-01-09T12:34:56.789Z] [info] [database] [12345] Connected to database
```
* Debug logs typically report application events that are useful when diagnosing a problem. Investigations into application failures need the “W” words: Who, What, When, Where and Why
  * Who was using the object when it failed?
  * Where in the code did the object fail?
  * What was the system doing when the object failed?
  * When did the failure occur (in absolute and relative terms)?
  * The reason why did the object fail?

Examples of good debug messages answering 5W questions:

```C++
// Who
logger.debug(""Object `User`({username}) encountered an error while using the database object, error code: {error_code}", username, error_code);
```
```C++
// Where, using the __FILE__ and __LINE__ macros
logger.debug("Database object failed at line {line} in file {file}", __LINE__, __FILE__);
```
```C++
// What was the system doing when the object failed?
logger.debug("Database object failed while executing the query: {query}", query);
```
```C++
// When did the failure occur (in absolute and relative terms)?
logger.debug("Database object failed at {timestamp}", timestamp);
logger.debug("Database object failed after {elapsed_time} seconds", elapsed_time);
```
```C++
// The reason why did the object fail?
logger.debug("Database object failed, error description: {error}, error code={error_code}", error, error_code);
```

* There are two practices that will help make logging more effective: logging context and structured logging.
  * Logging context: The context is the information that is relevant to the log message, basically, including answers to the “W” questions into the log entry
  * Structured logging: Structured logging is a way to log messages for easier processing of log messages, for example, by using a log aggregator or log filtering tool
* Including the file name and line number in the error message using the `__FILE__` and `__LINE__` macros could be useful for debugging
* Enable crash dump generation on Windows to get a stack trace of the crash

#### Logging Levels
* Use following logging levels:
  * `DEBUG` - for debugging purposes, should be disabled in production
  * `INFO` - for normal operation, should be enabled in production
  * `WARN` - Application events that may be an indication of a runtime problem, connected to the external environment
  * `ERROR` - Application events that may be an indication of a problem with the application, e.g. the state of the application is not correct, and the application may not be able to continue
* `DEBUG` and `INFO` events are typically non-error conditions that report the usual behavior of an application.


## Comments and Documentation

### General

There were times when detailed and exhaustive comments were considered a good thing. However, in the modern world of source control, it is much more important to keep the code itself clean and readable. The major problem with such a comments is that they tend to get out of sync with the code, and nobody wants to maintain them, so developers should maintain a tradeoff in the form of strictly minimal comment and wherever possible a self-documenting code. 

* Use comments in headers to describe the purpose of the class, method or function, in a form of [Doxygen](https://www.doxygen.nl/) comments
* Use comments to explain the purpose of code only in complex or non-obvious cases
* Whenever used, try to keep proper English grammar and spelling in comments
* Use either the `//` or `/* */` syntax, as long as you are consistent
* Start each file with license boilerplate
* When leaving `TODO` comments, always leave the information about who added the comment, when, and the number of the bug tracking system ticket: `// TODO [{username} - {date} - {ticket}]: description`

### Doxygen documentation

* Doxygen documentation is identified by the `///` comment marker instead of the usual `//`
* Otherwise, start Doxygen comments with `/**` combination and end them with `*/`
* Doxygen documentation is placed before the declaration of the class, method or function
* Doxygen documentation is written in [Markdown](https://www.markdownguide.org/) format
* You can generate an API documentation directly from the source code using [Doxygen](https://www.doxygen.nl/) or [Sphinx](https://www.sphinx-doc.org/en/master/) in a number of formats, including HTML, PDF, and LaTeX

Here is an imaginary example of Doxygen code documentation for a C++ function

```C++
/**
 * @brief Calculates the square of a number
 *
 * This function calculates the square of a number by multiplying it by itself
 *
 * @param x The number to square
 * @return The square of the number
 */
int square(int x) {
  return x * x;
}
```

The documentation starts with a brief description of the function, followed by a more detailed description if necessary. The `@param` tag specifies the name and description of a function parameter, and the `@return` tag specifies the description of the return value. Any of tags can be omitted.

Some short and minimal reference on [Doxygen tags](https://www.doxygen.nl/manual/commands.html):

* `@brief` tag describes the purpose of the class, method or function
* `@param` tag describes the purpose of each function parameter
* `@return` tag describes the purpose of the return value
* `@warning` tag adds a warning
* `@todo` tag adds a todo item
* `@example` tag adds an example of how to use a class, method or function

#### Best practices for using Doxygen

* Start with a brief description. Full description could be omitted if it's obvious from the code
* Use proper formatting and Markdown syntax
* Document parameters and return values not just by repeating the signature, but rather by describing the purpose, constraints and corner cases
* Document if the function has any side effects (e.g., modifying a global variable or calling other functions)
* Document if the function is thread-safe and what exceptions it can throw
* Keep the documentation both minimal and complete. The compiler or even static analyzer can't check if the documentation is correct

### Class documentation
* The class comment should provide the reader with enough information to know how and when to use the class, as well as any additional considerations necessary to correctly use the class
* Describe if necessary constness of methods and class in general
* Describe if necessary thread-safety considerations and behavior of the class in a multithreaded environment
* Describe internal exception safety guarantees of the class
* The class comment is often a good place for a small example code snippet demonstrating a simple and focused usage of the class.


### Function documentation
* Generally, should contain with the verb phrase, e.g "Opens the file"
* Should describe what state the object is left in after the method is called
* Should describe the behavior of the method in the presence of exceptions
* Should describe the behavior of the method in the presence of multithreading
* If this is trivial, just skip the comment, leaving empty Doxygen header for consistency and future changes

### Publicly available headers and interfaces

Specifically for public headers and interfaces, code documentation should be both more verbose and detailed, and more accurate, since it is the only source of information for developers who use the library. Normally it should be separately reviewed by the library owner and the library user every release.

* Provide usage examples with the `@example` tag for all publicly available functions and classes to show users how to use them in their own code
* Document any dependencies: If your library or interface relies on any external dependencies (e.g., other libraries or system libraries), make sure to mention them and specify the required version numbers
* Document any limitations or known issues of your APIs

For such a headers, it is recommended to use some additional Doxygen tags:
* `@file` tag describes the purpose of the file
* `@example` tag adds an example of how to use the class, method or function
* `@see` tag references other classes, methods or functions
* `@deprecated` tag marks a class, method or function as deprecated

### Do not comment out code

Leaving commented out code in the source file is a big NO for a number of reasons

* Clutter and confusion: commented out code can clutter the source file and make it more difficult to read and understand. 
* It can also be confusing for other developers (or yourself) to see code that is no longer being used, but is still present in the file, and what would happen if it were uncommented again
* Maintenance: commented out code requires maintenance just like any other code. If the code is no longer needed, it should be removed to reduce the maintenance burden. If the code is needed again in the future, it should be restored from version control, where we can use tags to find the exact version of the code that was commented out
* Security: commented out code may contain sensitive information or security vulnerabilities that could be exploited if the code is accidentally uncommented and executed

In general, it's a good idea to keep the source file clean and free of unnecessary code, including commented out code. 
In the age of developed source control, there is no need to keep commented out code in the source file.
You can create a tag in the version control system to mark the version of the code that was commented out, and then restore it from the version control system if necessary.

If you need to temporarily (and/or conditionally) disable a piece of code, and have strict necessity to keep it in the source file, use `#ifdef` to switch the access to code. You can pass a command line argument to the compiler to switch the code availability, or use a macro defined in the source file.

<div style="page-break-after: always;"></div>
