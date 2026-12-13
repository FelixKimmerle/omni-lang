// The `omni` command line tool: load a language, then parse, compile and run
// a program written in it, optionally printing every intermediate stage.
//
//     omni examples/tiny/tiny.lang examples/tiny/fib.tiny
//     omni examples/brainfuck/hello.lang                 (program embedded after %%)
//     omni examples/thesis/rr.lang --dump-chart          (grammar only: parse and show)
#include "pipeline.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

namespace {

const char* kUsage = R"(usage: omni <language.lang> [program] [options]

Loads a language definition and runs a program written in it. The program is
read from the given file, or else from the part of the .lang file after a
line containing only %%.

options:
  --dump-grammar    the grammar after expanding X*, X+ and X?
  --dump-tokens     the tokens produced by the lexer
  --dump-chart      all Earley sets (LRE: LR(0) states with origin lists)
  --dump-tree       the parse tree
  --dump-types      the parse tree with the type of every node (needs a typing section)
  --dump-core       the Core program produced by the semantic actions
  --dump-bytecode   the compiled bytecode
  --stats           sizes of the chart and timings of the stages
  --earley          use the plain Earley recognizer instead of LRE
  --no-leo          disable Leo's optimisation (to compare chart sizes)
  --parse-only      stop after parsing (automatic without a semantics section)
  -h, --help        this text
)";

struct Options {
    std::string language_path;
    std::string program_path;
    bool dump_grammar = false, dump_tokens = false, dump_chart = false, dump_tree = false;
    bool dump_types = false, dump_core = false, dump_bytecode = false, stats = false, parse_only = false;
    omni::ParseOptions parse;
};

/// Measures and prints how long each stage takes (with --stats).
class Stopwatch {
public:
    explicit Stopwatch(bool enabled) : enabled_(enabled) {}
    void lap(const char* stage)
    {
        auto now = std::chrono::steady_clock::now();
        if (enabled_) {
            double ms = std::chrono::duration<double, std::milli>(now - last_).count();
            std::cerr << "  " << stage << ": " << ms << " ms\n";
        }
        last_ = now;
    }

private:
    bool enabled_;
    std::chrono::steady_clock::time_point last_ = std::chrono::steady_clock::now();
};

void section(const char* title) { std::cout << "==== " << title << " ====\n"; }

int run(const Options& options)
{
    Stopwatch watch(options.stats);
    std::unique_ptr<omni::Language> language = omni::load_language_file(options.language_path);
    watch.lap("load language");

    std::shared_ptr<const omni::SourceFile> program =
        options.program_path.empty() ? language->embedded_program : omni::SourceFile::load(options.program_path);
    if (!program) {
        throw omni::Error("no program: pass a program file, or put one after a %% line in the .lang file");
    }
    if (options.dump_grammar) {
        section("grammar");
        std::cout << language->grammar.to_string();
    }

    std::vector<omni::Token> tokens = language->lexer.tokenize(*program);
    watch.lap("lex");
    if (options.dump_tokens) {
        section("tokens");
        for (const omni::Token& token : tokens) {
            std::cout << token.loc.to_string() << "  " << language->grammar.symbol(token.kind).name << "  '"
                      << token.text << "'\n";
        }
    }

    std::unique_ptr<omni::ParseForest> forest =
        omni::recognize(*language, tokens, omni::end_of(*program), options.parse);
    watch.lap(options.parse.parser == omni::ParserKind::Lre ? "LRE recognizer" : "Earley recognizer");
    if (options.dump_chart) {
        section("chart");
        std::cout << forest->dump();
    }
    if (options.stats) std::cerr << "  " << forest->summary() << "\n";

    omni::ParseTree tree = omni::ParseTree::build(*forest);
    watch.lap("parse tree");
    for (const std::string& warning : tree.warnings()) std::cerr << "warning: " << warning << "\n";
    if (options.dump_tree) {
        section("parse tree");
        std::cout << tree.dump();
    }
    omni::TypeInfo types = omni::check_types(*language, tree);
    if (language->has_typing) watch.lap("type check");
    if (options.dump_types) {
        section("types");
        std::cout << (language->has_typing ? types.dump(tree) : "(the language has no typing section)\n");
    }
    if (options.parse_only || !language->has_semantics) {
        if (!options.dump_tree && !options.dump_chart && !options.dump_types) std::cout << "parsed successfully\n";
        return 0;
    }

    omni::core::Program core = omni::lower(*language, tree);
    watch.lap("lowering");
    if (options.dump_core) {
        section("Core");
        std::cout << omni::core::format_statements(core.body);
    }

    omni::Chunk chunk = omni::compile(core);
    watch.lap("compile");
    if (options.dump_bytecode) {
        section("bytecode");
        std::cout << chunk.disassemble();
    }
    if (options.dump_grammar || options.dump_tokens || options.dump_chart || options.dump_tree || options.dump_types ||
        options.dump_core || options.dump_bytecode) {
        section("output");
    }

    omni::HeapStats heap = omni::execute(chunk, std::cin, std::cout);
    watch.lap("run");
    if (heap.leaked > 0) {
        std::cout.flush();
        std::cerr << "warning: memory leak: " << heap.leaked << " object(s) allocated with new were never deleted\n";
    }
    if (options.stats) {
        std::cerr << "  heap: " << heap.allocated << " objects allocated, " << heap.collections
                  << " garbage collections freed " << heap.freed << "\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv)
{
    Options options;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            std::cout << kUsage;
            return 0;
        }
        if (arg == "--dump-grammar") options.dump_grammar = true;
        else if (arg == "--dump-tokens") options.dump_tokens = true;
        else if (arg == "--dump-chart") options.dump_chart = true;
        else if (arg == "--dump-tree") options.dump_tree = true;
        else if (arg == "--dump-types") options.dump_types = true;
        else if (arg == "--dump-core") options.dump_core = true;
        else if (arg == "--dump-bytecode") options.dump_bytecode = true;
        else if (arg == "--stats") options.stats = true;
        else if (arg == "--no-leo") options.parse.use_leo = false;
        else if (arg == "--earley") options.parse.parser = omni::ParserKind::Earley;
        else if (arg == "--parse-only") options.parse_only = true;
        else if (arg.rfind("--", 0) == 0) {
            std::cerr << "unknown option " << arg << "\n\n" << kUsage;
            return 2;
        } else positional.push_back(arg);
    }
    if (positional.empty() || positional.size() > 2) {
        std::cerr << kUsage;
        return 2;
    }
    options.language_path = positional[0];
    if (positional.size() == 2) options.program_path = positional[1];

    int status = 1;
    try {
        // Deep recursion (long lists, deep nesting) needs a big stack.
        omni::run_with_large_stack([&] { status = run(options); });
    } catch (const omni::Error& error) {
        std::cout.flush();
        std::cerr << error.format();
        return 1;
    }
    return status;
}
