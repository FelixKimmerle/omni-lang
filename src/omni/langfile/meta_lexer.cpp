#include "langfile/meta_lexer.hpp"

#include <cctype>

namespace omni {

namespace {
// Longest first, so that "::=" is not read as ":" ":" "=".
constexpr std::string_view kPunctuation[] = {
    "::=", "=>", "==", "!=", "<=", ">=", "&&", "||", ":=", "->", ";", "{", "}", "(", ")", "[", "]", "|",
    ":",   "=",  "*",  "+",  "?",  "-",  "!",  "<",  ">",  "/",  "%",  ",",  "$", "@", ".", "^", "&",
};

bool is_identifier_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool is_identifier_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
}  // namespace

std::string describe(const MetaToken& token)
{
    switch (token.kind) {
    case MetaToken::Kind::End: return "the end of the file";
    case MetaToken::Kind::String: return "the string \"" + token.text + "\"";
    case MetaToken::Kind::Integer: return "the number " + token.text;
    case MetaToken::Kind::Identifier: return "'" + token.text + "'";
    case MetaToken::Kind::Punct: return "'" + token.text + "'";
    }
    return "?";
}

MetaLexer::MetaLexer(const SourceFile& file, std::size_t end) : file_(file), text_(file.text()), end_(end) {}

void MetaLexer::fail(const MetaToken& at, const std::string& message) const { throw Error(at.loc, message); }

void MetaLexer::skip_whitespace_and_comments()
{
    while (pos_ < end_) {
        char c = text_[pos_];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++pos_;
        } else if (c == '/' && pos_ + 1 < end_ && text_[pos_ + 1] == '/') {
            while (pos_ < end_ && text_[pos_] != '\n') ++pos_;
        } else if (c == '/' && pos_ + 1 < end_ && text_[pos_ + 1] == '*') {
            SourceLoc start = here();
            pos_ += 2;
            while (pos_ + 1 < end_ && !(text_[pos_] == '*' && text_[pos_ + 1] == '/')) ++pos_;
            if (pos_ + 1 >= end_) throw Error(start, "unterminated /* comment");
            pos_ += 2;
        } else {
            return;
        }
    }
}

MetaToken MetaLexer::lex()
{
    skip_whitespace_and_comments();
    MetaToken token;
    token.loc = here();
    if (pos_ >= end_) {
        token.kind = MetaToken::Kind::End;
        return token;
    }
    char c = text_[pos_];

    if (is_identifier_start(c)) {
        std::size_t start = pos_;
        while (pos_ < end_ && is_identifier_char(text_[pos_])) ++pos_;
        token.kind = MetaToken::Kind::Identifier;
        token.text = text_.substr(start, pos_ - start);
        return token;
    }
    if (std::isdigit(static_cast<unsigned char>(c))) {
        std::size_t start = pos_;
        while (pos_ < end_ && std::isdigit(static_cast<unsigned char>(text_[pos_]))) ++pos_;
        token.kind = MetaToken::Kind::Integer;
        token.text = text_.substr(start, pos_ - start);
        return token;
    }
    if (c == '"') {
        ++pos_;
        token.kind = MetaToken::Kind::String;
        while (true) {
            if (pos_ >= end_ || text_[pos_] == '\n') throw Error(token.loc, "unterminated string");
            char s = text_[pos_++];
            if (s == '"') break;
            if (s == '\\') {
                if (pos_ >= end_) throw Error(token.loc, "unterminated string");
                char e = text_[pos_++];
                switch (e) {
                case 'n': token.text += '\n'; break;
                case 't': token.text += '\t'; break;
                case 'r': token.text += '\r'; break;
                case '0': token.text += '\0'; break;
                default: token.text += e; break;  // \" \\ and anything else
                }
            } else {
                token.text += s;
            }
        }
        return token;
    }
    for (std::string_view p : kPunctuation) {
        if (text_.compare(pos_, p.size(), p) == 0 && pos_ + p.size() <= end_) {
            pos_ += p.size();
            token.kind = MetaToken::Kind::Punct;
            token.text = std::string(p);
            return token;
        }
    }
    throw Error(token.loc, std::string("unexpected character '") + c + "'");
}

const MetaToken& MetaLexer::peek()
{
    if (!peeked_) peeked_ = lex();
    return *peeked_;
}

MetaToken MetaLexer::next()
{
    MetaToken token = peek();
    peeked_.reset();
    return token;
}

bool MetaLexer::check(std::string_view text)
{
    const MetaToken& token = peek();
    return (token.kind == MetaToken::Kind::Punct || token.kind == MetaToken::Kind::Identifier) && token.text == text;
}

bool MetaLexer::accept(std::string_view text)
{
    if (!check(text)) return false;
    next();
    return true;
}

MetaToken MetaLexer::expect(std::string_view text, std::string_view context)
{
    if (!check(text)) {
        fail(peek(), "expected '" + std::string(text) + "' " + std::string(context) + ", found " + describe(peek()));
    }
    return next();
}

MetaToken MetaLexer::expect_identifier(std::string_view context)
{
    if (peek().kind != MetaToken::Kind::Identifier) {
        fail(peek(), "expected a name " + std::string(context) + ", found " + describe(peek()));
    }
    return next();
}

MetaToken MetaLexer::expect_integer(std::string_view context)
{
    if (peek().kind != MetaToken::Kind::Integer) {
        fail(peek(), "expected a number " + std::string(context) + ", found " + describe(peek()));
    }
    return next();
}

bool MetaLexer::at_regex()
{
    if (peeked_) fail(*peeked_, "internal error: at_regex called after peek");
    skip_whitespace_and_comments();
    return pos_ < end_ && text_[pos_] == '/';
}

std::pair<std::string, SourceLoc> MetaLexer::read_regex()
{
    // A peeked token would already have consumed the '/' as punctuation.
    if (peeked_) fail(*peeked_, "internal error: read_regex called after peek");
    skip_whitespace_and_comments();
    SourceLoc start = here();
    if (pos_ >= end_ || text_[pos_] != '/') {
        throw Error(start, "expected a regular expression like /[0-9]+/");
    }
    ++pos_;
    std::string pattern;
    while (true) {
        if (pos_ >= end_ || text_[pos_] == '\n') throw Error(start, "unterminated regular expression");
        char c = text_[pos_++];
        if (c == '/') break;
        pattern += c;
        if (c == '\\' && pos_ < end_) pattern += text_[pos_++];  // keep escapes, incl. \/
    }
    return {pattern, start};
}

}  // namespace omni
