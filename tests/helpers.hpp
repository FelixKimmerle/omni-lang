// Shortcuts used by the tests: load a language from a string, run a program.
#pragma once

#include "pipeline.hpp"

#include <memory>
#include <sstream>
#include <string>

namespace test {

inline std::unique_ptr<omni::Language> language(const std::string& text)
{
    return omni::load_language(std::make_shared<const omni::SourceFile>("test.lang", text));
}

inline std::unique_ptr<omni::Language> language_file(const std::string& relative_path)
{
    return omni::load_language_file(std::string(OMNI_PROJECT_DIR) + "/" + relative_path);
}

inline std::string read_file(const std::string& relative_path)
{
    return omni::SourceFile::load(std::string(OMNI_PROJECT_DIR) + "/" + relative_path)->text();
}

/// Runs `program` and returns everything it printed.
inline std::string run(const omni::Language& lang, const std::string& program, const std::string& input = "",
                       const omni::ParseOptions& options = {}, const omni::ExecuteOptions& execute_options = {})
{
    omni::SourceFile file("program", program);
    std::istringstream in(input);
    std::ostringstream out;
    omni::run_program(lang, file, in, out, options, execute_options);
    return out.str();
}

/// Everything the parser produces for `program`, kept alive together.
/// Each part sits behind a unique_ptr because the later stages keep pointers
/// to the earlier ones, so they must not move when a Parsed is returned.
struct Parsed {
    std::unique_ptr<omni::SourceFile> file;
    std::unique_ptr<std::vector<omni::Token>> tokens;
    std::unique_ptr<omni::ParseForest> forest;
    std::unique_ptr<omni::ParseTree> tree;
};

inline Parsed parse(const omni::Language& lang, const std::string& program, const omni::ParseOptions& options = {})
{
    Parsed p;
    p.file = std::make_unique<omni::SourceFile>("program", program);
    p.tokens = std::make_unique<std::vector<omni::Token>>(lang.lexer.tokenize(*p.file));
    p.forest = omni::recognize(lang, *p.tokens, omni::end_of(*p.file), options);
    omni::run_with_large_stack([&] { p.tree = std::make_unique<omni::ParseTree>(omni::ParseTree::build(*p.forest)); });
    return p;
}

}  // namespace test
