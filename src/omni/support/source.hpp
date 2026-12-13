// =============================================================================
// support/source.hpp — source files, positions and error messages
// =============================================================================
//
// Every stage of the pipeline can fail because of something a *user* wrote:
// a typo in the .lang file, an unknown character in the program, a syntax
// error, a division by zero at run time. A useful message points at the exact
// place in the text, so a `SourceLoc` travels through all stages:
//
//     token  ->  parse tree node  ->  Core IR node  ->  bytecode instruction
//
// That way even a runtime error inside the VM can say "fib.tiny:7:13".
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace omni {

/// An immutable text file held in memory.
///
/// Positions inside the file are byte offsets. To turn an offset into a
/// "line:column" pair for humans we remember where every line starts and
/// binary-search that table (see `line_column`).
class SourceFile {
public:
    /// `first_line` is the line number of the first character. It is 1 for an
    /// ordinary file. A program embedded at the end of a .lang file (after a
    /// line containing only `%%`) is cut out into its own SourceFile but keeps
    /// its original line numbers, so messages match what the editor shows.
    SourceFile(std::string name, std::string text, int first_line = 1);

    /// Reads a whole file from disk. Throws `omni::Error` if that fails.
    static std::shared_ptr<const SourceFile> load(const std::string& path);

    const std::string& name() const { return name_; }
    const std::string& text() const { return text_; }

    struct LineColumn {
        int line;    // 1-based
        int column;  // 1-based, counted in bytes
    };
    LineColumn line_column(std::size_t offset) const;

    /// The text of one line (without its line break), by line number.
    std::string_view line_text(int line) const;

private:
    std::string name_;
    std::string text_;
    int first_line_;
    std::vector<std::size_t> line_starts_;  // offset of the first byte of every line
};

/// A position in a source file: just a pointer and an offset, cheap to copy.
///
/// Ownership rule: a SourceFile must outlive every SourceLoc that points into
/// it. In practice the `Language` object and the CLI keep the files alive
/// through `std::shared_ptr` for the whole run.
struct SourceLoc {
    const SourceFile* file = nullptr;
    std::size_t offset = 0;

    bool valid() const { return file != nullptr; }
    /// "file:line:column", or "<unknown location>".
    std::string to_string() const;
};

/// The single exception type of the project. Everything the user can get
/// wrong ends up as an `Error` with a location and a message.
class Error : public std::runtime_error {
public:
    Error(SourceLoc loc, const std::string& message);
    explicit Error(const std::string& message) : Error(SourceLoc{}, message) {}

    const SourceLoc& loc() const { return loc_; }
    const std::string& message() const { return message_; }

    /// The error formatted like a compiler diagnostic, with the source line
    /// and a caret under the offending column:
    ///
    ///     fib.tiny:3:9: error: unexpected "=", expected one of: NUMBER, NAME
    ///         3 |     x = = 3;
    ///           |         ^
    ///
    /// The text is built in the constructor, while the SourceFile surely
    /// still exists: an exception may well outlive the objects of the stage
    /// that threw it.
    const std::string& format() const { return formatted_; }

private:
    SourceLoc loc_;
    std::string message_;
    std::string formatted_;
};

/// Runs `work` on a helper thread that has a very large stack and waits for
/// it. Exceptions thrown by `work` are re-thrown in the caller.
///
/// Why: building the parse tree, lowering and compiling are written as plain
/// recursive functions because recursion mirrors the tree structure and is the
/// clearest way to explain them. The recursion depth grows with the nesting
/// (and, for the parse-tree builder, with the length of lists), so a long
/// program could overflow the default 8 MiB stack. A big stack is the
/// simplest cure; the memory is only reserved, pages are allocated on use.
void run_with_large_stack(const std::function<void()>& work, std::size_t stack_bytes = std::size_t{1} << 30);

}  // namespace omni
