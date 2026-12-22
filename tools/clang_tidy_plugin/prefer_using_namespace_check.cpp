/**
 * @file prefer_using_namespace_check.cpp
 * @brief clang-tidy plugin with UrlShortener project checks.
 *
 * Implements the `.cpp` namespace rules of docs/dev/cpp_coding_standard.md
 * ("Namespaces"):
 *
 * - `urlshortener-prefer-using-namespace`: named `namespace ... { }` blocks are
 *   allowed only in headers. In a `.cpp` file, definitions are written with
 *   qualified names after `using namespace X;` (X declared in the paired
 *   header), and file-local code goes in an unnamed namespace.
 * - `urlshortener-using-namespace-paired-header`: in a `.cpp` file, a
 *   using-directive may name only a namespace declared in the paired header
 *   (same file stem, e.g. `admin_routes.cpp` / `admin_routes.hpp`). Names from
 *   any other namespace are brought in with using-declarations
 *   (`using std::vector;`).
 *
 * Both are warnings: a deliberate exception is silenced with
 * `// NOLINT(<check>)` on the reported line.
 */

#include <string>

#include <clang-tidy/ClangTidyCheck.h>
#include <clang-tidy/ClangTidyModule.h>
#include <clang-tidy/ClangTidyModuleRegistry.h>
#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/Path.h>

using namespace clang::ast_matchers;

namespace
{

/**
 * @brief Tells whether a file name has a C/C++ header extension.
 * @param name The file name or path.
 * @return True for `.h`, `.hpp`, `.hh` and `.hxx`.
 */
bool isHeaderName(llvm::StringRef name)
{
    return name.ends_with(".h") || name.ends_with(".hpp") || name.ends_with(".hh") || name.ends_with(".hxx");
}

/**
 * @brief Returns the name of the translation unit's main file.
 * @param sm The source manager of the translation unit.
 * @return The main file path, or an empty string when it has no file entry.
 */
llvm::StringRef mainFileName(const clang::SourceManager& sm)
{
    const clang::OptionalFileEntryRef main_file = sm.getFileEntryRefForID(sm.getMainFileID());
    return main_file ? main_file->getName() : llvm::StringRef();
}

/**
 * @brief Reports a named namespace block in a `.cpp` file.
 *
 * Every named namespace block whose parent is the translation unit (or an
 * unnamed namespace) is reported once; namespaces nested in it, including the
 * inner parts of `namespace a::b { }`, are covered by that report. Not
 * reported: unnamed namespaces (internal linkage), namespaces listed in the
 * `IgnoredNamespaces` option (default `std`, where explicit specializations
 * live), and any namespace when the translation unit's main file is a header.
 */
class PreferUsingNamespaceCheck : public clang::tidy::ClangTidyCheck
{
public:
    /**
     * @brief Constructs the check and reads its options.
     * @param name The check name as registered.
     * @param context The clang-tidy context; must outlive the check.
     */
    PreferUsingNamespaceCheck(llvm::StringRef name, clang::tidy::ClangTidyContext* context)
        : ClangTidyCheck(name, context)
        , _ignored_namespaces(Options.get("IgnoredNamespaces", "std").str())
    {
    }

    /**
     * @brief Writes the check options so `--dump-config` shows them.
     * @param opts The option map to fill.
     */
    void storeOptions(clang::tidy::ClangTidyOptions::OptionMap& opts) override
    {
        Options.store(opts, "IgnoredNamespaces", _ignored_namespaces);
    }

    /**
     * @brief Restricts the check to C++.
     * @param lang_opts The language options of the translation unit.
     * @return True for C++ translation units.
     */
    bool isLanguageVersionSupported(const clang::LangOptions& lang_opts) const override { return lang_opts.CPlusPlus; }

    /**
     * @brief Matches outermost named namespaces in the main file.
     * @param finder The match finder to register with.
     */
    void registerMatchers(MatchFinder* finder) override
    {
        finder->addMatcher(
            namespaceDecl(isExpansionInMainFile(),
                          unless(isAnonymous()),
                          anyOf(hasParent(translationUnitDecl()), hasParent(namespaceDecl(isAnonymous()))))
                .bind("ns"),
            this);
    }

    /**
     * @brief Emits the diagnostic for one matched namespace block.
     * @param result The match result holding the bound `ns` node.
     */
    void check(const MatchFinder::MatchResult& result) override
    {
        const auto* ns = result.Nodes.getNodeAs<clang::NamespaceDecl>("ns");
        if (ns == nullptr || isHeaderName(mainFileName(*result.SourceManager))) {
            return;
        }
        const std::string qualified = writtenName(*ns);
        if (isIgnored(qualified)) {
            return;
        }
        diag(ns->getLocation(),
             "namespace block '%0' in a .cpp file; namespace blocks belong in headers: use 'using namespace "
             "%0;' (if the paired header declares it) with qualified definitions, or an unnamed namespace for "
             "file-local code")
            << qualified;
    }

private:
    /**
     * @brief Returns the name as written in the block head: for
     * `namespace a::b { }` that is `a::b`, not just `a`.
     * @param ns The outermost namespace of the block.
     * @return The qualified name of the innermost namespace of the head.
     */
    static std::string writtenName(const clang::NamespaceDecl& ns)
    {
        const clang::NamespaceDecl* innermost = &ns;
        bool descended = true;
        while (descended) {
            descended = false;
            for (const clang::Decl* child : innermost->decls()) {
                const auto* nested = llvm::dyn_cast<clang::NamespaceDecl>(child);
                if (nested != nullptr && nested->isNested()) {
                    innermost = nested;
                    descended = true;
                    break;
                }
            }
        }
        return innermost->getQualifiedNameAsString();
    }

    /**
     * @brief Tells whether a namespace is in, or nested in, an ignored one.
     * @param qualified The fully qualified namespace name.
     * @return True when the outermost component is listed in
     * `IgnoredNamespaces` (semicolon-separated).
     */
    bool isIgnored(const std::string& qualified) const
    {
        const llvm::StringRef outermost = llvm::StringRef(qualified).split("::").first;
        llvm::StringRef rest = _ignored_namespaces;
        while (!rest.empty()) {
            const auto [item, tail] = rest.split(';');
            if (item.trim() == outermost) {
                return true;
            }
            rest = tail;
        }
        return false;
    }

    std::string _ignored_namespaces;  ///< Semicolon-separated outermost namespaces to skip.
};

/**
 * @brief Reports a using-directive in a `.cpp` file whose namespace is not
 * declared in the paired header.
 *
 * The paired header is any header with the same file stem as the main file
 * (`admin_routes.cpp` → `admin_routes.hpp`). A namespace counts as declared
 * there when one of its declarations is located in that header; for
 * `namespace a::b { }` that includes both `a` and `a::b`. A `.cpp` file
 * without a paired header (e.g. `main.cpp`, tests) may not use any
 * using-directive. Directives in headers are not handled here.
 */
class UsingNamespacePairedHeaderCheck : public clang::tidy::ClangTidyCheck
{
public:
    /**
     * @brief Constructs the check.
     * @param name The check name as registered.
     * @param context The clang-tidy context; must outlive the check.
     */
    UsingNamespacePairedHeaderCheck(llvm::StringRef name, clang::tidy::ClangTidyContext* context)
        : ClangTidyCheck(name, context)
    {
    }

    /**
     * @brief Restricts the check to C++.
     * @param lang_opts The language options of the translation unit.
     * @return True for C++ translation units.
     */
    bool isLanguageVersionSupported(const clang::LangOptions& lang_opts) const override { return lang_opts.CPlusPlus; }

    /**
     * @brief Matches every using-directive in the main file.
     * @param finder The match finder to register with.
     */
    void registerMatchers(MatchFinder* finder) override
    {
        finder->addMatcher(usingDirectiveDecl(isExpansionInMainFile()).bind("using"), this);
    }

    /**
     * @brief Emits the diagnostic for a directive naming a namespace that
     * the paired header does not declare.
     * @param result The match result holding the bound `using` node.
     */
    void check(const MatchFinder::MatchResult& result) override
    {
        const auto* directive = result.Nodes.getNodeAs<clang::UsingDirectiveDecl>("using");
        // The compiler adds an implicit directive for every unnamed namespace.
        if (directive == nullptr || directive->isImplicit()) {
            return;
        }
        const clang::SourceManager& sm = *result.SourceManager;
        const llvm::StringRef main_name = mainFileName(sm);
        if (main_name.empty() || isHeaderName(main_name)) {
            return;
        }
        const clang::NamespaceDecl* nominated = directive->getNominatedNamespace();
        if (nominated == nullptr || declaredInPairedHeader(*nominated, sm, llvm::sys::path::stem(main_name))) {
            return;
        }
        diag(directive->getLocation(),
             "using-directive for namespace '%0', which the paired header does not declare; use "
             "using-declarations for its names instead (e.g. 'using %0::name;')")
            << nominated->getQualifiedNameAsString();
    }

private:
    /**
     * @brief Tells whether a declaration of a namespace lies in a header with
     * the given file stem.
     * @param ns The namespace named by the directive.
     * @param sm The source manager of the translation unit.
     * @param stem The file stem of the main file.
     * @return True when the paired header declares (opens) the namespace.
     */
    static bool declaredInPairedHeader(const clang::NamespaceDecl& ns,
                                       const clang::SourceManager& sm,
                                       llvm::StringRef stem)
    {
        for (const clang::NamespaceDecl* redecl : ns.redecls()) {
            const clang::SourceLocation location = sm.getExpansionLoc(redecl->getLocation());
            if (location.isInvalid() || sm.isInMainFile(location)) {
                continue;
            }
            const clang::OptionalFileEntryRef file = sm.getFileEntryRefForID(sm.getFileID(location));
            if (file && isHeaderName(file->getName()) && llvm::sys::path::stem(file->getName()) == stem) {
                return true;
            }
        }
        return false;
    }
};

/** @brief The clang-tidy module grouping the UrlShortener project checks. */
class UrlShortenerTidyModule : public clang::tidy::ClangTidyModule
{
public:
    /**
     * @brief Registers the project checks.
     * @param factories The factory table to register with.
     */
    void addCheckFactories(clang::tidy::ClangTidyCheckFactories& factories) override
    {
        factories.registerCheck<PreferUsingNamespaceCheck>("urlshortener-prefer-using-namespace");
        factories.registerCheck<UsingNamespacePairedHeaderCheck>("urlshortener-using-namespace-paired-header");
    }
};

}  // namespace

// NOLINTNEXTLINE(cert-err58-cpp,fuchsia-statically-constructed-objects): plugin registration hook
static clang::tidy::ClangTidyModuleRegistry::Add<UrlShortenerTidyModule> k_registration("urlshortener-module",
                                                                                        "UrlShortener project checks.");
