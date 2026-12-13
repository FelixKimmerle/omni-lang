// Build script for omni, using nobcpp (https://github.com/FelixKimmerle/nobcpp).
//
// Bootstrap once, then let the script rebuild itself whenever it changes:
//
//     c++ -std=c++20 -o nobcpp nobcpp.cpp
//     ./nobcpp                                   debug build of everything
//     ./nobcpp release                           optimised build (use this for big programs)
//     ./nobcpp run omni -- examples/tiny/tiny.lang examples/tiny/fib.tiny
//     ./nobcpp run omni_tests                    the unit and end-to-end tests
//
// Layout:
//     src/omni/   the library: lexer, grammar, Earley parser, lowering, compiler, VM
//     src/cli/    the `omni` command line tool
//     tests/      a small self-made test framework and the tests
#include "nobcpp.hpp"

#include <filesystem>

int main(int argc, char** argv)
{
    nob::rebuild_self(__FILE__, argc, argv, {"nobcpp.hpp"});

    nob::Build b(argc, argv);
    b.flags.std = 20;
    b.flags.warnings = nob::Warnings::Extra;

    // All .cpp files below src/omni are compiled into one static library. The directory
    // becomes a public include directory, so code includes e.g. "earley/chart.hpp".
    auto omni = b.static_lib("omni", "src/omni");

    auto cli = b.executable("omni", "src/cli");
    cli->link(omni);

    // The tests read the example .lang files, so they need to know where the project lives.
    auto tests = b.executable("omni_tests", "tests");
    tests->link(omni);
    tests->flags.defines.push_back("OMNI_PROJECT_DIR=\"" + std::filesystem::current_path().generic_string() + "\"");

    return b.run();
}
