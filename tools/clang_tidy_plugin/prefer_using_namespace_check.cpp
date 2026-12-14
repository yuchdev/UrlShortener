/**
 * @file prefer_using_namespace_check.cpp
 * @brief clang-tidy plugin with UrlShortener project checks.
 *
 * Registers `urlshortener-prefer-using-namespace`, which implements the
 * "prefer" rule of docs/dev/cpp_coding_standard.md ("Namespaces"): in a `.cpp`
 * file, function and method definitions should not be enclosed in a named
 * `namespace ... { }` block; a `using namespace X;` with class-qualified
 * methods and fully qualified free functions is preferred. It is a warning,
 * not an error: a developer who chooses the block keeps it and silences the
 * diagnostic with `// NOLINT(urlshortener-prefer-using-namespace)` on the
 * namespace line.
 */

#include <string>

#include <clang-tidy/ClangTidyCheck.h>
#include <clang-tidy/ClangTidyModule.h>
#include <clang-tidy/ClangTidyModuleRegistry.h>
#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <llvm/ADT/StringRef.h>

using namespace clang::ast_matchers;

namespace
{

/**
 * @brief Reports a named namespace block in a `.cpp` file that directly
 * encloses function or method definitions.
 *
 * Anonymous namespaces are never reported (they give internal linkage), nor
 * are inline namespaces, namespaces listed in the `IgnoredNamespaces` option
 * (default `std`, where explicit specializations live), or any namespace when
 * the translation unit's main file is a header.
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
    bool isLanguageVersionSupported(const clang::LangOptions& lang_opts) const override
    {
        return lang_opts.CPlusPlus;
    }

    /**
     * @brief Matches named, non-inline namespaces in the main file that have a
     * function (or function template) definition as a direct child.
     * @param finder The match finder to register with.
     */
    void registerMatchers(MatchFinder* finder) override
    {
        const auto function_definition = functionDecl(isDefinition(), unless(isImplicit()));
        finder->addMatcher(
            namespaceDecl(isExpansionInMainFile(),
                          unless(isAnonymous()),
                          unless(isInline()),
                          anyOf(has(function_definition), has(functionTemplateDecl(has(function_definition)))))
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
        if (ns == nullptr) {
            return;
        }
        const clang::SourceManager& sm = *result.SourceManager;
        if (isHeader(sm)) {
            return;
        }
        const std::string qualified = ns->getQualifiedNameAsString();
        if (isIgnored(qualified)) {
            return;
        }
        diag(ns->getLocation(),
             "function definitions are enclosed in namespace '%0'; prefer 'using namespace %0;' "
             "with class-qualified methods and fully qualified free functions")
            << qualified;
    }

private:
    /**
     * @brief Tells whether the translation unit's main file is a header.
     * @param sm The source manager of the translation unit.
     * @return True when the main file has a header extension.
     */
    static bool isHeader(const clang::SourceManager& sm)
    {
        const clang::OptionalFileEntryRef main_file = sm.getFileEntryRefForID(sm.getMainFileID());
        if (!main_file) {
            return false;
        }
        const llvm::StringRef name = main_file->getName();
        return name.ends_with(".h") || name.ends_with(".hpp") || name.ends_with(".hh") || name.ends_with(".hxx");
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
    }
};

}  // namespace

// NOLINTNEXTLINE(cert-err58-cpp,fuchsia-statically-constructed-objects): plugin registration hook
static clang::tidy::ClangTidyModuleRegistry::Add<UrlShortenerTidyModule> k_registration(
    "urlshortener-module",
    "UrlShortener project checks.");
