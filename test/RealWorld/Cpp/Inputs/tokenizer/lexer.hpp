// RealWorld C++ corpus (FR-46), project `tokenizer`: a streaming lexer.
//
// The MEMBER-FUNCTION member of the corpus: a class with a defaulted
// constructor over default member initializers, one mutating method, and several `const` accessors
// -- and deliberately NO virtual method, NO base class, NO reference, NO
// template, NO pointer data member. Chosen because a character-at-a-time
// state-machine lexer is the canonical shape of hand-written parsers in
// embedded and protocol code: all state is scalar, all input is pushed in, and
// the object never owns a heap buffer. It is the direct realistic analogue of
// what the W2.2 method wave landed on feature fixtures.
#ifndef TOKENIZER_LEXER_HPP
#define TOKENIZER_LEXER_HPP

/// Token classes the lexer counts.
enum class TokenKind {
  TOK_NONE = 0,
  TOK_WORD = 1,
  TOK_NUMBER = 2,
  TOK_PUNCT = 3
};

/// A character-at-a-time lexer that classifies runs of input into words,
/// numbers, and punctuation, tracking the longest word seen.
class Lexer {
public:
  Lexer();

  /// Folds one input character into the running classification.
  void feed(char c);

  /// Closes any run still open (call once after the last `feed`).
  void finish();

  int words() const;
  int numbers() const;
  int punct() const;
  int longest_word() const;

private:
  TokenKind state_ = TokenKind::TOK_NONE; ///< The run currently open.
  int run_ = 0;                            ///< Length of the currently open run.
  int words_ = 0;
  int numbers_ = 0;
  int punct_ = 0;
  int longest_ = 0;
};

#endif
