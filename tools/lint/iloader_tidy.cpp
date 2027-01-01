// iLoader rule checks for clang-tidy. Load with: clang-tidy --load=<build>/tools/lint/libiloader-tidy.so
//
//   iloader-decls-at-top     variables are declared at the top of the function body, nowhere else
//   iloader-no-auto          the auto keyword is not used anywhere
//   iloader-no-lambda        lambda expressions are not used
//   iloader-no-goto          goto (including computed goto) is not used
//   iloader-no-macro-decls   macros do not declare variables

#include <clang-tidy/ClangTidyCheck.h>
#include <clang-tidy/ClangTidyModule.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <clang/Lex/Lexer.h>
#include <clang/Lex/PPCallbacks.h>
#include <clang/Lex/Preprocessor.h>
#include <llvm/ADT/DenseSet.h>

#include <memory>
#include <optional>

using namespace clang;
using namespace clang::ast_matchers;
using namespace clang::tidy;

namespace iloader_tidy
{

static bool
DeclaresVariable (const DeclStmt * stmt)
{
    for (const Decl * decl : stmt->decls ())
    {
        if (isa<VarDecl> (decl))
        {
            return true;
        }
    }
    return false;
}

// Visits everything below the leading declaration block of a function body and reports
// any variable declared there.
class NestedDeclVisitor : public RecursiveASTVisitor<NestedDeclVisitor>
{
    public:
    explicit NestedDeclVisitor (ClangTidyCheck & check) :
        check (check)
    {
    }

    bool
    TraverseDeclStmt (DeclStmt * stmt)
    {
        // Local types, static_assert and using-declarations are not variables. Not descending
        // also keeps member functions of local classes out: they are checked on their own.
        if (!DeclaresVariable (stmt))
        {
            return true;
        }
        check.diag (stmt->getBeginLoc (), "variable declared inside a nested scope or statement; declare it at the top of the function");
        TraverseInitializers (stmt);
        return true;
    }

    bool
    TraverseCXXForRangeStmt (CXXForRangeStmt * stmt)
    {
        check.diag (stmt->getForLoc (), "range-based for declares its loop variable; declare an index at the top of the function and use a plain for loop");
        TraverseStmt (stmt->getInit ());
        TraverseStmt (stmt->getRangeInit ());
        TraverseStmt (stmt->getBody ());
        return true;
    }

    // Lambdas are reported by iloader-no-lambda; their bodies would only add noise here.
    bool
    TraverseLambdaExpr (LambdaExpr *)
    {
        return true;
    }

    void
    TraverseInitializers (DeclStmt * stmt)
    {
        for (Decl * decl : stmt->decls ())
        {
            VarDecl * var = dyn_cast<VarDecl> (decl);
            if (var != nullptr && var->getInit () != nullptr)
            {
                TraverseStmt (var->getInit ());
            }
        }
    }

    private:
    ClangTidyCheck & check;
};

class DeclsAtTopCheck : public ClangTidyCheck
{
    public:
    using ClangTidyCheck::ClangTidyCheck;

    bool
    isLanguageVersionSupported (const LangOptions & lang) const override
    {
        return lang.CPlusPlus;
    }

    void
    registerMatchers (MatchFinder * finder) override
    {
        finder->addMatcher (functionDecl (isDefinition (), unless (isInstantiated ()), unless (isImplicit ())).bind ("fn"), this);
    }

    void
    check (const MatchFinder::MatchResult & result) override
    {
        const FunctionDecl * fn   = result.Nodes.getNodeAs<FunctionDecl> ("fn");
        CompoundStmt *       body = dyn_cast_or_null<CompoundStmt> (fn->getBody ());
        if (body == nullptr)
        {
            return;
        }
        const CXXMethodDecl * method = dyn_cast<CXXMethodDecl> (fn);
        if (method != nullptr && method->getParent ()->isLambda ())
        {
            return;
        }

        NestedDeclVisitor visitor (*this);
        bool              seen_statement = false;
        for (Stmt * stmt : body->body ())
        {
            DeclStmt * decl = dyn_cast<DeclStmt> (stmt);
            // Local types, static_assert and using-declarations may sit in the top block too.
            if (decl != nullptr && !DeclaresVariable (decl))
            {
                continue;
            }
            if (decl != nullptr)
            {
                if (seen_statement)
                {
                    diag (decl->getBeginLoc (), "variable declared after the first statement; move it to the top of the function");
                }
                visitor.TraverseInitializers (decl);
                continue;
            }
            seen_statement = true;
            visitor.TraverseStmt (stmt);
        }
    }
};

class NoMacroDeclsCheck : public ClangTidyCheck
{
    public:
    using ClangTidyCheck::ClangTidyCheck;

    void
    registerMatchers (MatchFinder * finder) override
    {
        finder->addMatcher (varDecl (unless (parmVarDecl ()), unless (isImplicit ()), unless (isInstantiated ())).bind ("var"), this);
    }

    void
    check (const MatchFinder::MatchResult & result) override
    {
        const VarDecl *       var = result.Nodes.getNodeAs<VarDecl> ("var");
        const SourceManager & sm  = *result.SourceManager;
        SourceLocation        loc = var->getLocation ();
        if (!loc.isMacroID ())
        {
            return;
        }
        SourceLocation expansion = sm.getExpansionLoc (loc);
        if (sm.isInSystemHeader (expansion))
        {
            return;
        }
        diag (expansion, "variable '%0' is declared by a macro; declare it explicitly at the top of the function") << var->getName ();
    }
};

class NoLambdaCheck : public ClangTidyCheck
{
    public:
    using ClangTidyCheck::ClangTidyCheck;

    void
    registerMatchers (MatchFinder * finder) override
    {
        finder->addMatcher (lambdaExpr ().bind ("lambda"), this);
    }

    void
    check (const MatchFinder::MatchResult & result) override
    {
        const LambdaExpr * lambda = result.Nodes.getNodeAs<LambdaExpr> ("lambda");
        diag (lambda->getBeginLoc (), "lambdas are not allowed; use a named static function (or a struct with a Less method for sorting)");
    }
};

class NoGotoCheck : public ClangTidyCheck
{
    public:
    using ClangTidyCheck::ClangTidyCheck;

    void
    registerMatchers (MatchFinder * finder) override
    {
        finder->addMatcher (gotoStmt ().bind ("goto"), this);
        // A computed goto needs a label address (&&label), so flagging those covers it.
        finder->addMatcher (addrLabelExpr ().bind ("goto"), this);
    }

    void
    check (const MatchFinder::MatchResult & result) override
    {
        const Stmt * stmt = result.Nodes.getNodeAs<Stmt> ("goto");
        diag (stmt->getBeginLoc (), "goto is not allowed");
    }
};

// 'auto' has exactly one meaning in C++20 (type deduction), so every auto token is a violation.
// Scanning tokens instead of the AST also catches it in macros, trailing return types and
// uninstantiated templates.
class AutoScanner : public PPCallbacks
{
    public:
    AutoScanner (ClangTidyCheck & check, const SourceManager & sm, const LangOptions & lang) :
        check (check), sm (sm), lang (lang)
    {
    }

    void
    FileChanged (SourceLocation loc, FileChangeReason reason, SrcMgr::CharacteristicKind kind, FileID) override
    {
        if (reason != EnterFile || kind != SrcMgr::C_User)
        {
            return;
        }
        FileID file = sm.getFileID (loc);
        if (file.isValid ())
        {
            files.insert (file);
        }
    }

    void
    EndOfMainFile () override
    {
        files.insert (sm.getMainFileID ());
        for (FileID file : files)
        {
            Scan (file);
        }
    }

    private:
    void
    Scan (FileID file)
    {
        std::optional<llvm::MemoryBufferRef> buffer = sm.getBufferOrNone (file);
        if (!buffer)
        {
            return;
        }
        Lexer lexer (file, *buffer, sm, lang);
        Token token;
        bool  at_end = false;
        while (!at_end)
        {
            at_end = lexer.LexFromRawLexer (token);
            if (token.is (tok::raw_identifier) && token.getRawIdentifier () == "auto")
            {
                check.diag (token.getLocation (), "'auto' is not allowed; write the type out");
            }
        }
    }

    ClangTidyCheck &       check;
    const SourceManager &  sm;
    const LangOptions &    lang;
    llvm::DenseSet<FileID> files;
};

class NoAutoCheck : public ClangTidyCheck
{
    public:
    using ClangTidyCheck::ClangTidyCheck;

    void
    registerPPCallbacks (const SourceManager & sm, Preprocessor * pp, Preprocessor *) override
    {
        pp->addPPCallbacks (std::make_unique<AutoScanner> (*this, sm, pp->getLangOpts ()));
    }
};

class IloaderModule : public ClangTidyModule
{
    public:
    void
    addCheckFactories (ClangTidyCheckFactories & factories) override
    {
        factories.registerCheck<DeclsAtTopCheck> ("iloader-decls-at-top");
        factories.registerCheck<NoAutoCheck> ("iloader-no-auto");
        factories.registerCheck<NoLambdaCheck> ("iloader-no-lambda");
        factories.registerCheck<NoGotoCheck> ("iloader-no-goto");
        factories.registerCheck<NoMacroDeclsCheck> ("iloader-no-macro-decls");
    }
};

}        // namespace iloader_tidy

static ClangTidyModuleRegistry::Add<iloader_tidy::IloaderModule> registration ("iloader-module", "iLoader project rule checks.");
