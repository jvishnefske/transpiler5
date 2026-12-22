// RealWorld C++ corpus (FR-46), project `tokenizer`: lexer body.
// See lexer.hpp for the shape rationale.
#include "lexer.hpp"

static TokenKind classify(char c) {
  if (c >= '0' && c <= '9')
    return TokenKind::TOK_NUMBER;
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
    return TokenKind::TOK_WORD;
  if (c == ' ' || c == '\t' || c == '\n')
    return TokenKind::TOK_NONE;
  return TokenKind::TOK_PUNCT;
}

Lexer::Lexer() = default;

void Lexer::feed(char c) {
  TokenKind kind = classify(c);
  if (kind == state_ && kind != TokenKind::TOK_PUNCT && kind != TokenKind::TOK_NONE) {
    run_ = run_ + 1;
    return;
  }
  finish();
  state_ = kind;
  run_ = 1;
  if (kind == TokenKind::TOK_PUNCT) {
    punct_ = punct_ + 1;
    state_ = TokenKind::TOK_NONE;
    run_ = 0;
  }
}

void Lexer::finish() {
  if (state_ == TokenKind::TOK_WORD) {
    words_ = words_ + 1;
    if (run_ > longest_)
      longest_ = run_;
  } else if (state_ == TokenKind::TOK_NUMBER) {
    numbers_ = numbers_ + 1;
  }
  state_ = TokenKind::TOK_NONE;
  run_ = 0;
}

int Lexer::words() const { return words_; }
int Lexer::numbers() const { return numbers_; }
int Lexer::punct() const { return punct_; }
int Lexer::longest_word() const { return longest_; }
