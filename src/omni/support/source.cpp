#include "support/source.hpp"

#include <algorithm>
#include <exception>
#include <fstream>
#include <sstream>

#if defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#define OMNI_HAVE_PTHREADS 1
#endif

namespace omni {

// ---------------------------------------------------------------------------
// SourceFile
// ---------------------------------------------------------------------------

SourceFile::SourceFile(std::string name, std::string text, int first_line)
    : name_(std::move(name)), text_(std::move(text)), first_line_(first_line)
{
    line_starts_.push_back(0);
    for (std::size_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n') {
            line_starts_.push_back(i + 1);
        }
    }
}

std::shared_ptr<const SourceFile> SourceFile::load(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw Error("cannot open file '" + path + "'");
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return std::make_shared<const SourceFile>(path, buffer.str());
}

SourceFile::LineColumn SourceFile::line_column(std::size_t offset) const
{
    // upper_bound finds the first line that starts *after* the offset; the
    // line we are in is the one before it.
    auto next_line = std::upper_bound(line_starts_.begin(), line_starts_.end(), offset);
    std::size_t index = static_cast<std::size_t>(next_line - line_starts_.begin()) - 1;
    return {first_line_ + static_cast<int>(index), static_cast<int>(offset - line_starts_[index]) + 1};
}

std::string_view SourceFile::line_text(int line) const
{
    if (line < first_line_ || line - first_line_ >= static_cast<int>(line_starts_.size())) {
        return {};
    }
    std::size_t index = static_cast<std::size_t>(line - first_line_);
    std::size_t begin = line_starts_[index];
    std::size_t end = index + 1 < line_starts_.size() ? line_starts_[index + 1] : text_.size();
    while (end > begin && (text_[end - 1] == '\n' || text_[end - 1] == '\r')) {
        --end;
    }
    return std::string_view(text_).substr(begin, end - begin);
}

// ---------------------------------------------------------------------------
// SourceLoc and Error
// ---------------------------------------------------------------------------

std::string SourceLoc::to_string() const
{
    if (!valid()) {
        return "<unknown location>";
    }
    auto [line, column] = file->line_column(offset);
    return file->name() + ":" + std::to_string(line) + ":" + std::to_string(column);
}

static std::string headline(const SourceLoc& loc, const std::string& message)
{
    return loc.valid() ? loc.to_string() + ": error: " + message : "error: " + message;
}

static std::string format_diagnostic(const SourceLoc& loc, const std::string& message)
{
    std::string out = headline(loc, message) + "\n";
    if (!loc.valid()) {
        return out;
    }
    auto [line, column] = loc.file->line_column(loc.offset);
    std::string_view text = loc.file->line_text(line);
    std::string number = std::to_string(line);

    out += "    " + number + " | " + std::string(text) + "\n";
    out += "    " + std::string(number.size(), ' ') + " | ";
    // Copy tabs from the source line so the caret lines up in every editor.
    for (int i = 0; i + 1 < column && i < static_cast<int>(text.size()); ++i) {
        out += text[static_cast<std::size_t>(i)] == '\t' ? '\t' : ' ';
    }
    out += "^\n";
    return out;
}

Error::Error(SourceLoc loc, const std::string& message)
    : std::runtime_error(headline(loc, message)), loc_(loc), message_(message), formatted_(format_diagnostic(loc, message))
{
}

// ---------------------------------------------------------------------------
// run_with_large_stack
// ---------------------------------------------------------------------------

#ifdef OMNI_HAVE_PTHREADS
namespace {
struct StackJob {
    const std::function<void()>* work;
    std::exception_ptr error;
};

void* run_stack_job(void* argument)
{
    auto* job = static_cast<StackJob*>(argument);
    try {
        (*job->work)();
    } catch (...) {
        job->error = std::current_exception();
    }
    return nullptr;
}
}  // namespace
#endif

void run_with_large_stack(const std::function<void()>& work, std::size_t stack_bytes)
{
#ifdef OMNI_HAVE_PTHREADS
    StackJob job{&work, nullptr};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, stack_bytes);
    pthread_t thread;
    bool started = pthread_create(&thread, &attributes, run_stack_job, &job) == 0;
    pthread_attr_destroy(&attributes);
    if (!started) {
        work();  // could not get a big stack: just try with the normal one
        return;
    }
    pthread_join(thread, nullptr);
    if (job.error) {
        std::rethrow_exception(job.error);
    }
#else
    (void)stack_bytes;
    work();
#endif
}

}  // namespace omni
