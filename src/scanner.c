/* Copyright (C) 2025 ironmoon <me@ironmoon.dev>
 *
 * This file is part of tree-sitter-pyret.
 *
 * tree-sitter-pyret is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Affero General Public License
 * as published by the Free Software Foundation, either version 3 of
 * the License, or (at your option) any later version.
 *
 * tree-sitter-pyret is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with tree-sitter-pyret. If not, see <https://www.gnu.org/licenses/>.
 */

#include <wctype.h>

#include "tree_sitter/alloc.h"
#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"

typedef enum {
  PAREN_NO_SPACE,
  PAREN_SPACE,
  PAREN_AFTER_BRACE,
  LANGLE,
  RANGLE,
  LT,
  GT,
  LBRACE,
  ERROR_SENTINEL
} TokenType;

typedef enum {
  NORMAL,
  PREV_WHITESPACE,
  PREV_BRACE,
} ScannerPrev;

typedef struct {
  ScannerPrev prev;
} Scanner;

void* tree_sitter_pyret_external_scanner_create() {
  return ts_calloc(1, sizeof(Scanner));
}

void tree_sitter_pyret_external_scanner_destroy(void* payload) {
  ts_free((Scanner*)payload);
}

unsigned tree_sitter_pyret_external_scanner_serialize(void* payload,
                                                      char* buffer) {
  Scanner* scanner = (Scanner*)payload;
  buffer[0] = (char)scanner->prev;
  return 1;
}
void tree_sitter_pyret_external_scanner_deserialize(void* payload, char* buffer,
                                                    unsigned length) {
  Scanner* scanner = (Scanner*)payload;
  if (length >= 1) {
    scanner->prev = (ScannerPrev)buffer[0];
  } else {
    scanner->prev = NORMAL;
  }
}

static inline void advance(TSLexer* lexer) { lexer->advance(lexer, false); }

static inline void skip(TSLexer* lexer) { lexer->advance(lexer, true); }

// Pyret gives `(` a different meaning depending on what comes before it:
// `f(x)` is a call, `f (x)` is `f` followed by a parenthesised expression, and
// `{(x): x}` is a lambda. When the parser accepts only some of the paren
// tokens here (as after `(` or `[`, where a call can't start), we return one
// it accepts, so that `((a + b) > c)` and `f((a))` parse.
static inline bool handle_paren(Scanner* state, TSLexer* lexer,
                                const bool* valid_symbols, bool after_space) {
  if (lexer->lookahead != '(') return false;

  TokenType order[3];
  if (state->prev == PREV_BRACE && !after_space) {
    order[0] = PAREN_AFTER_BRACE;
    order[1] = PAREN_NO_SPACE;
    order[2] = PAREN_SPACE;
  } else if (after_space) {
    order[0] = PAREN_SPACE;
    order[1] = PAREN_AFTER_BRACE;
    order[2] = PAREN_NO_SPACE;
  } else {
    order[0] = PAREN_NO_SPACE;
    order[1] = PAREN_SPACE;
    order[2] = PAREN_AFTER_BRACE;
  }

  for (int i = 0; i < 3; i++) {
    if (valid_symbols[order[i]]) {
      lexer->result_symbol = order[i];
      advance(lexer);
      state->prev = NORMAL;
      return true;
    }
  }

  lexer->log(lexer, "Invalid ( encountered.");
  return false;
}

// `{` is lexed here so that we know whether a `(` directly follows it.
static inline bool handle_brace(Scanner* state, TSLexer* lexer) {
  lexer->result_symbol = LBRACE;
  advance(lexer);
  state->prev = lexer->lookahead == '(' ? PREV_BRACE : NORMAL;
  return true;
}

static inline bool handle_angle(Scanner* state, TSLexer* lexer,
                                const bool* valid_symbols) {
  if (lexer->lookahead == '<') {
    advance(lexer);
    lexer->mark_end(lexer);

    // <- is handled as a "bad-op" in the official grammar, here we just ensure
    // that tree-sitter handles it
    if (lexer->lookahead == '>' || lexer->lookahead == '=' ||
        lexer->lookahead == '-')
      return false;

    bool trailing_ws = (lexer->eof(lexer) || iswspace(lexer->lookahead) ||
                        lexer->lookahead == '#');
    if (state->prev == PREV_WHITESPACE && trailing_ws && valid_symbols[LT]) {
      lexer->result_symbol = LT;
    } else if (valid_symbols[LANGLE]) {
      lexer->result_symbol = LANGLE;
    } else {
      lexer->log(lexer, "Invalid < encountered.");
    }

    state->prev = NORMAL;
    return true;
  } else if (lexer->lookahead == '>') {
    advance(lexer);
    lexer->mark_end(lexer);

    if (lexer->lookahead == '=') return false;

    bool trailing_ws = (lexer->eof(lexer) || iswspace(lexer->lookahead) ||
                        lexer->lookahead == '#');
    if (state->prev == PREV_WHITESPACE && trailing_ws && valid_symbols[GT]) {
      lexer->result_symbol = GT;
    } else if (valid_symbols[RANGLE]) {
      lexer->result_symbol = RANGLE;
    } else {
      return false;
    }
    state->prev = NORMAL;
    return true;
  }

  return false;
}

bool tree_sitter_pyret_external_scanner_scan(void* payload, TSLexer* lexer,
                                             const bool* valid_symbols) {
  if (valid_symbols[ERROR_SENTINEL]) {
    return false;
  }

  Scanner* state = (Scanner*)payload;

  // The start of the file counts as whitespace, so a file can begin with `(`.
  bool after_space = lexer->get_column(lexer) == 0;
  while (iswspace(lexer->lookahead)) {
    skip(lexer);
    after_space = true;
  }

  if (valid_symbols[LBRACE] && lexer->lookahead == '{') {
    return handle_brace(state, lexer);
  }

  if (((valid_symbols[LANGLE] || valid_symbols[LT]) &&
       lexer->lookahead == '<') ||
      ((valid_symbols[RANGLE] || valid_symbols[GT]) &&
       lexer->lookahead == '>')) {
    state->prev = after_space ? PREV_WHITESPACE : NORMAL;
    return handle_angle(state, lexer, valid_symbols);
  }

  if (valid_symbols[PAREN_NO_SPACE] || valid_symbols[PAREN_SPACE] ||
      valid_symbols[PAREN_AFTER_BRACE]) {
    return handle_paren(state, lexer, valid_symbols, after_space);
  }

  return false;
}
