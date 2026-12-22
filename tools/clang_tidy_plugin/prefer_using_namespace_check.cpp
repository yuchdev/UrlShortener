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
 *
 * `urlshortener-prefer-using-namespace` carries a fix-it when the rewrite is
 * meaning-preserving: the block head becomes `using namespace X;`, the closing
 * brace is removed, and free functions and variables get the `X::` qualifier.
 */

#include <set>
#include <string>
#include <vector>

#include <clang-tidy/ClangTidyCheck.h>
#include <clang-tidy/ClangTidyModule.h>
#include <clang-tidy/ClangTidyModuleRegistry.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <clang/Basic/SourceManager.h>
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
 * @brief Tells whether a declaration of a namespace lies in a header with the
 * given file stem (the paired header of the main file).
 * @param ns The namespace to look up.
 * @param sm The source manager of the translation unit.
 * @param stem The file stem of the main file.
 * @return True when the paired header declares (opens) the namespace.
 */
bool declaredInPairedHeader(const clang::NamespaceDecl& ns, const clang::SourceManager& sm, llvm::StringRef stem)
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

/**
 * @brief Returns the innermost namespace of a C++17 nested namespace head.
 * @param ns The outermost namespace of the block.
 * @return `a::b` for `namespace a::b { }`; `ns` itself when the head names one
 * namespace.
 */
const clang::NamespaceDecl* innermostOfHead(const clang::NamespaceDecl& ns)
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
    return innermost;
}

/**
 * @brief Returns the namespace context of a declaration context, skipping
 * inline namespaces (such as libc++'s `std::__1`).
 * @param context The context to start from.
 * @return The nearest enclosing non-inline namespace or the translation unit.
 */
const clang::DeclContext* outerNamespaceContext(const clang::DeclContext* context)
{
    context = context->getEnclosingNamespaceContext();
    while (const auto* ns = llvm::dyn_cast<clang::NamespaceDecl>(context)) {
        if (!ns->isInline()) {
            break;
        }
        context = ns->getParent()->getEnclosingNamespaceContext();
    }
    return context;
}

/**
 * @brief Tells whether a name declared in a context can be found by
 * unqualified lookup at global scope after `using namespace <target>;`.
 * @param context The context the name is declared in.
 * @param target The namespace named by the using-directive.
 * @return True for the global namespace and for `target` itself.
 */
bool visibleAfterDirective(const clang::DeclContext* context, const clang::NamespaceDecl& target)
{
    const clang::DeclContext* outer = outerNamespaceContext(context);
    if (outer->isTranslationUnit()) {
        return true;
    }
    const auto* ns = llvm::dyn_cast<clang::NamespaceDecl>(outer);
    return ns != nullptr && ns->getCanonicalDecl() == target.getCanonicalDecl();
}

/**
 * @brief Checks that every name in a type written before a declarator (a
 * return type, a variable type) still resolves when the enclosing namespace
 * block is replaced by `using namespace <target>;` at global scope.
 *
 * An unqualified type name must be declared globally or in `target`; for a
 * qualified one, the leftmost qualifier must be (`std::`, `url_shortener::`,
 * `::`, or a member of `target`).
 */
class TypeScopeVisitor : public clang::RecursiveASTVisitor<TypeScopeVisitor>
{
public:
    /**
     * @brief Constructs the visitor.
     * @param target The namespace of the future using-directive; must outlive
     * the visitor.
     */
    explicit TypeScopeVisitor(const clang::NamespaceDecl& target)
        : _target(target)
    {
    }

    /** @return False once any name would stop resolving. */
    bool ok() const { return _ok; }

    /**
     * @brief Checks the leftmost qualifier of a qualified type; the qualified
     * type name itself is then exempt.
     * @param type_loc The elaborated type location.
     * @return Always true (keep traversing).
     */
    bool TraverseElaboratedTypeLoc(clang::ElaboratedTypeLoc type_loc)
    {
        if (const clang::NestedNameSpecifierLoc qualifier = type_loc.getQualifierLoc()) {
            checkQualifier(qualifier);
            _skip_name = true;
        }
        const bool result = clang::RecursiveASTVisitor<TypeScopeVisitor>::TraverseElaboratedTypeLoc(type_loc);
        _skip_name = false;
        return result;
    }

    /**
     * @brief Qualifiers are checked by TraverseElaboratedTypeLoc only.
     * @return Always true.
     */
    bool TraverseNestedNameSpecifierLoc(clang::NestedNameSpecifierLoc /*qualifier*/) { return true; }

    /** @brief Checks a class, struct, union or enum name. @return Always true. */
    bool VisitTagTypeLoc(clang::TagTypeLoc type_loc) { return checkName(type_loc.getDecl()); }

    /** @brief Checks a typedef or alias name. @return Always true. */
    bool VisitTypedefTypeLoc(clang::TypedefTypeLoc type_loc) { return checkName(type_loc.getTypedefNameDecl()); }

    /** @brief Checks a type brought in by a using-declaration. @return Always true. */
    bool VisitUsingTypeLoc(clang::UsingTypeLoc type_loc) { return checkName(type_loc.getFoundDecl()); }

    /** @brief Checks the template name of a specialization. @return Always true. */
    bool VisitTemplateSpecializationTypeLoc(clang::TemplateSpecializationTypeLoc type_loc)
    {
        return checkName(type_loc.getTypePtr()->getTemplateName().getAsTemplateDecl());
    }

private:
    /**
     * @brief Checks an unqualified type name, unless it is the name of a
     * qualified type whose qualifier was already checked.
     * @param decl The declaration the name refers to; null is accepted.
     * @return Always true.
     */
    bool checkName(const clang::NamedDecl* decl)
    {
        if (_skip_name) {
            _skip_name = false;
            return true;
        }
        if (decl != nullptr && !llvm::isa<clang::TemplateTypeParmDecl>(decl)
            && !visibleAfterDirective(decl->getDeclContext(), _target)) {
            _ok = false;
        }
        return true;
    }

    /**
     * @brief Checks the leftmost component of a nested-name-specifier.
     * @param qualifier The qualifier as written.
     */
    void checkQualifier(clang::NestedNameSpecifierLoc qualifier)
    {
        while (qualifier.getPrefix()) {
            qualifier = qualifier.getPrefix();
        }
        const clang::NestedNameSpecifier* leftmost = qualifier.getNestedNameSpecifier();
        switch (leftmost->getKind()) {
            case clang::NestedNameSpecifier::Global:
                return;
            case clang::NestedNameSpecifier::Namespace:
                _ok = _ok && visibleAfterDirective(leftmost->getAsNamespace()->getParent(), _target);
                return;
            case clang::NestedNameSpecifier::NamespaceAlias:
                _ok = _ok && visibleAfterDirective(leftmost->getAsNamespaceAlias()->getDeclContext(), _target);
                return;
            case clang::NestedNameSpecifier::TypeSpec:
            case clang::NestedNameSpecifier::TypeSpecWithTemplate:
                if (const clang::TagDecl* tag = leftmost->getAsType()->getAsTagDecl()) {
                    _ok = _ok && visibleAfterDirective(tag->getDeclContext(), _target);
                    return;
                }
                if (const auto* typedef_type = leftmost->getAsType()->getAs<clang::TypedefType>()) {
                    _ok = _ok && visibleAfterDirective(typedef_type->getDecl()->getDeclContext(), _target);
                    return;
                }
                _ok = false;
                return;
            default:
                _ok = false;
                return;
        }
    }

    const clang::NamespaceDecl& _target;  ///< Namespace of the future using-directive.
    bool _ok = true;  ///< False once a name would stop resolving.
    bool _skip_name = false;  ///< The next type name is qualified (already checked).
};

/**
 * @brief Tells whether a declaration has a redeclaration outside the main file
 * (normally in the paired header), so a qualified definition is legal.
 * @param decl Any redeclarable declaration.
 * @param sm The source manager of the translation unit.
 * @return True when some redeclaration lies outside the main file.
 */
template<typename Decl>
bool declaredOutsideMainFile(const Decl& decl, const clang::SourceManager& sm)
{
    for (const Decl* redecl : decl.redecls()) {
        const clang::SourceLocation location = sm.getExpansionLoc(redecl->getLocation());
        if (location.isValid() && !sm.isInMainFile(location)) {
            return true;
        }
    }
    return false;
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
        const clang::NamespaceDecl* innermost = innermostOfHead(*ns);
        const std::string qualified = innermost->getQualifiedNameAsString();
        if (isIgnored(qualified)) {
            return;
        }
        const std::vector<clang::FixItHint> fixes = buildFix(*ns, *innermost, *result.SourceManager, *result.Context);
        auto diagnostic = diag(ns->getLocation(),
                               "namespace block '%0' in a .cpp file; namespace blocks belong in headers: use "
                               "'using namespace %0;' (if the paired header declares it) with qualified "
                               "definitions, or an unnamed namespace for file-local code")
            << qualified;
        for (const clang::FixItHint& fix : fixes) {
            diagnostic << fix;
        }
    }

    /**
     * @brief Forgets the directives inserted for the previous translation unit.
     */
    void onStartOfTranslationUnit() override { _directive_added.clear(); }

private:
    /**
     * @brief Builds the fix-it that replaces the block by `using namespace X;`
     * and qualified definitions, or nothing when the rewrite is not certainly
     * meaning-preserving.
     *
     * Offered only when the head is a single (C++17 nested) namespace name
     * declared in the paired header, the block is not part of a macro, and the
     * block contains only definitions of entities declared outside the main
     * file: methods, free functions, function templates and variables, whose
     * leading types still resolve at global scope. Free functions and
     * variables get the `X::` qualifier; methods already carry their class.
     * @param outer The outermost namespace of the block.
     * @param innermost The namespace named by the head (`X`).
     * @param sm The source manager of the translation unit.
     * @param context The AST context of the translation unit.
     * @return The edits, or an empty vector when no fix is offered.
     */
    std::vector<clang::FixItHint> buildFix(const clang::NamespaceDecl& outer,
                                           const clang::NamespaceDecl& innermost,
                                           const clang::SourceManager& sm,
                                           clang::ASTContext& context)
    {
        if (outer.getBeginLoc().isMacroID() || outer.getRBraceLoc().isMacroID()
            || !declaredInPairedHeader(innermost, sm, llvm::sys::path::stem(mainFileName(sm)))) {
            return {};
        }
        const std::string qualifier = innermost.getQualifiedNameAsString() + "::";
        std::vector<clang::FixItHint> qualify;
        for (const clang::Decl* child : innermost.decls()) {
            if (child->isImplicit()) {
                continue;
            }
            const clang::Decl* subject = child;
            if (const auto* function_template = llvm::dyn_cast<clang::FunctionTemplateDecl>(child)) {
                subject = function_template->getTemplatedDecl();
            }
            if (const auto* function = llvm::dyn_cast<clang::FunctionDecl>(subject)) {
                if (!function->isThisDeclarationADefinition() || !leadingTypeResolves(*function, innermost)) {
                    return {};
                }
                if (function->getQualifier() != nullptr) {
                    continue;  // out-of-line method: `Class::method` is already qualified
                }
                if (llvm::isa<clang::CXXMethodDecl>(function) || !declaredOutsideMainFile(*function, sm)) {
                    return {};
                }
                qualify.push_back(clang::FixItHint::CreateInsertion(function->getLocation(), qualifier));
                continue;
            }
            if (const auto* variable = llvm::dyn_cast<clang::VarDecl>(subject)) {
                if (!variable->isThisDeclarationADefinition() || variable->getTypeSourceInfo() == nullptr) {
                    return {};
                }
                TypeScopeVisitor visitor(innermost);
                visitor.TraverseTypeLoc(variable->getTypeSourceInfo()->getTypeLoc());
                if (!visitor.ok()) {
                    return {};
                }
                if (variable->getQualifier() != nullptr) {
                    continue;  // static data member: already qualified
                }
                if (!declaredOutsideMainFile(*variable, sm)) {
                    return {};
                }
                qualify.push_back(clang::FixItHint::CreateInsertion(variable->getLocation(), qualifier));
                continue;
            }
            return {};  // classes, nested namespaces, using-declarations, ...: needs a human
        }

        const clang::SourceLocation head_end = findOpeningBrace(innermost, sm);
        if (head_end.isInvalid()) {
            return {};
        }
        std::vector<clang::FixItHint> fixes;
        const std::string directive = needsDirective(innermost, sm, context)
            ? "using namespace " + innermost.getQualifiedNameAsString() + ";"
            : std::string();
        fixes.push_back(clang::FixItHint::CreateReplacement(
            clang::CharSourceRange::getCharRange(outer.getBeginLoc(), head_end.getLocWithOffset(1)), directive));
        fixes.push_back(clang::FixItHint::CreateRemoval(closingBraceRange(outer, sm)));
        fixes.insert(fixes.end(), qualify.begin(), qualify.end());
        return fixes;
    }

    /**
     * @brief Tells whether a function's return type (written before its name)
     * still resolves after the rewrite. Trailing return types are looked up in
     * the function's scope and always resolve.
     * @param function The function definition.
     * @param target The namespace of the future using-directive.
     * @return True when the rewrite cannot break the return type.
     */
    static bool leadingTypeResolves(const clang::FunctionDecl& function, const clang::NamespaceDecl& target)
    {
        const clang::FunctionTypeLoc type_loc = function.getFunctionTypeLoc();
        if (!type_loc) {
            return false;
        }
        if (const auto* prototype = type_loc.getTypePtr()->getAs<clang::FunctionProtoType>()) {
            if (prototype->hasTrailingReturn()) {
                return true;
            }
        }
        TypeScopeVisitor visitor(target);
        visitor.TraverseTypeLoc(type_loc.getReturnLoc());
        return visitor.ok();
    }

    /**
     * @brief Finds the `{` that opens the block.
     * @param innermost The namespace named by the head.
     * @param sm The source manager of the translation unit.
     * @return The brace location, or an invalid location when the head is
     * unusual (a `;` or the end of the buffer comes first).
     */
    static clang::SourceLocation findOpeningBrace(const clang::NamespaceDecl& innermost, const clang::SourceManager& sm)
    {
        const clang::SourceLocation name = innermost.getLocation();
        bool invalid = false;
        const char* text = sm.getCharacterData(name, &invalid);
        if (invalid) {
            return {};
        }
        for (unsigned offset = 0; text[offset] != '\0'; ++offset) {
            if (text[offset] == '{') {
                return name.getLocWithOffset(static_cast<int>(offset));
            }
            if (text[offset] == ';') {
                return {};
            }
        }
        return {};
    }

    /**
     * @brief Returns the closing brace plus a `// namespace ...` comment that
     * follows it on the same line.
     * @param outer The outermost namespace of the block.
     * @param sm The source manager of the translation unit.
     * @return The character range to remove.
     */
    static clang::CharSourceRange closingBraceRange(const clang::NamespaceDecl& outer, const clang::SourceManager& sm)
    {
        const clang::SourceLocation brace = outer.getRBraceLoc();
        bool invalid = false;
        const char* text = sm.getCharacterData(brace, &invalid);
        unsigned length = 1;
        if (!invalid) {
            unsigned offset = 1;
            while (text[offset] == ' ' || text[offset] == '\t') {
                ++offset;
            }
            if (text[offset] == '/' && text[offset + 1] == '/') {
                while (text[offset] != '\0' && text[offset] != '\n' && text[offset] != '\r') {
                    ++offset;
                }
                length = offset;
            }
        }
        return clang::CharSourceRange::getCharRange(brace, brace.getLocWithOffset(static_cast<int>(length)));
    }

    /**
     * @brief Tells whether the fix has to insert `using namespace X;`: not when
     * the main file already has that directive at global scope or an earlier
     * block of this translation unit got it.
     * @param innermost The namespace named by the head.
     * @param sm The source manager of the translation unit.
     * @param context The AST context of the translation unit.
     * @return True when the directive must be inserted.
     */
    bool needsDirective(const clang::NamespaceDecl& innermost,
                        const clang::SourceManager& sm,
                        clang::ASTContext& context)
    {
        const clang::NamespaceDecl* canonical = innermost.getCanonicalDecl();
        if (_directive_added.count(canonical) != 0) {
            return false;
        }
        for (const clang::Decl* decl : context.getTranslationUnitDecl()->decls()) {
            const auto* directive = llvm::dyn_cast<clang::UsingDirectiveDecl>(decl);
            if (directive != nullptr && !directive->isImplicit() && sm.isInMainFile(directive->getLocation())
                && directive->getNominatedNamespace() != nullptr
                && directive->getNominatedNamespace()->getCanonicalDecl() == canonical) {
                return false;
            }
        }
        _directive_added.insert(canonical);
        return true;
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
    std::set<const clang::NamespaceDecl*> _directive_added;  ///< Directives already inserted in this TU.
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
