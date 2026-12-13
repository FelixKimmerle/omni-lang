// =============================================================================
// pipeline.hpp — the whole pipeline in one place
// =============================================================================
//
// This header is the public entry point of the library and also the best
// map of the project. A program goes through these stages:
//
//   .lang file ──load_language──▶ Language (grammar + lexer + semantic actions)
//
//   program text ──Lexer──▶ tokens                      lexer/lexer.hpp
//                ──recognize──▶ Earley sets              earley/lre.hpp (default)
//                                                        or earley/chart.hpp
//                ──ParseTree::build──▶ one parse tree    earley/parse_tree.hpp
//                ──check_types──▶ (types, or an error)   typing/checker.hpp  (if the language
//                                                        has a typing section)
//                ──lower──▶ Core program                 semantics/lowering.hpp
//                ──compile──▶ bytecode                   vm/compiler.hpp
//                ──execute──▶ output                     vm/vm.hpp
//
// Every stage throws omni::Error with a source location when something is
// wrong. The CLI (src/cli/main.cpp) calls the stages one by one so it can
// print the intermediate results; `run_program` below does it all at once.
#pragma once

#include "core/core_ast.hpp"
#include "earley/chart.hpp"
#include "earley/lre.hpp"
#include "earley/parse_tree.hpp"
#include "langfile/language.hpp"
#include "lexer/lexer.hpp"
#include "semantics/lowering.hpp"
#include "support/source.hpp"
#include "typing/checker.hpp"
#include "vm/compiler.hpp"
#include "vm/vm.hpp"

#include <iosfwd>
#include <memory>

namespace omni {

/// The location just after the last character of a file (for "unexpected
/// end of input").
inline SourceLoc end_of(const SourceFile& file) { return SourceLoc{&file, file.text().size()}; }

/// Runs the recognizer chosen in `options` (LRE by default, see
/// earley/forest.hpp) and returns its sets as a ParseForest.
inline std::unique_ptr<ParseForest> recognize(const Language& language, const std::vector<Token>& tokens,
                                              SourceLoc end_of_input, const ParseOptions& options = {})
{
    if (options.parser == ParserKind::Earley) {
        return std::make_unique<Chart>(Chart::parse(language.grammar, tokens, end_of_input, options));
    }
    return std::make_unique<LreChart>(
        LreChart::parse(language.grammar, tokens, end_of_input, options, language.automaton));
}

/// Parses, lowers, compiles and runs `program` in `language`. Runs on a
/// thread with a big stack (see run_with_large_stack). Returns the parser's
/// ambiguity warnings, if any.
inline std::vector<std::string> run_program(const Language& language, const SourceFile& program, std::istream& in,
                                            std::ostream& out, const ParseOptions& options = {},
                                            const ExecuteOptions& execute_options = {})
{
    std::vector<std::string> warnings;
    run_with_large_stack([&] {
        std::vector<Token> tokens = language.lexer.tokenize(program);
        std::unique_ptr<ParseForest> forest = recognize(language, tokens, end_of(program), options);
        ParseTree tree = ParseTree::build(*forest);
        warnings = tree.warnings();
        check_types(language, tree);
        core::Program core_program = lower(language, tree);
        Chunk chunk = compile(core_program);
        execute(chunk, in, out, execute_options);
    });
    return warnings;
}

}  // namespace omni
