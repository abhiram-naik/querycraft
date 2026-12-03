#include <gtest/gtest.h>

#include "lexer.h"
#include "value.h"

using namespace qc;

TEST(Lexer, BasicTokens) {
  auto t = tokenize("SELECT id, name FROM users WHERE age >= 21;");
  ASSERT_EQ(t.size(), 12u);
  EXPECT_EQ(t[0].kind, TokenKind::Identifier);
  EXPECT_EQ(t[0].text, "SELECT");
  EXPECT_EQ(t[2].text, ",");
  EXPECT_EQ(t[8].text, ">=");
  EXPECT_EQ(t[9].kind, TokenKind::Integer);
  EXPECT_EQ(t[10].text, ";");
  EXPECT_EQ(t[11].kind, TokenKind::End);
}

TEST(Lexer, NumbersAndStrings) {
  auto t = tokenize("3.14 42 1e3 'it''s' .5");
  EXPECT_EQ(t[0].kind, TokenKind::Real);
  EXPECT_EQ(t[1].kind, TokenKind::Integer);
  EXPECT_EQ(t[2].kind, TokenKind::Real);
  EXPECT_EQ(t[3].kind, TokenKind::String);
  EXPECT_EQ(t[3].text, "it's");
  EXPECT_EQ(t[4].kind, TokenKind::Real);
}

TEST(Lexer, NotEqualsAliasAndComments) {
  auto t = tokenize("a <> b -- trailing comment\n != c");
  EXPECT_EQ(t[1].text, "!=");
  EXPECT_EQ(t[3].text, "!=");
  EXPECT_EQ(t[4].text, "c");
}

TEST(Lexer, QuotedIdentifier) {
  auto t = tokenize("\"select\"");
  EXPECT_EQ(t[0].kind, TokenKind::Identifier);
  EXPECT_TRUE(t[0].quoted);
  EXPECT_EQ(t[0].text, "select");
}

TEST(Lexer, Errors) {
  EXPECT_THROW(tokenize("'unterminated"), DbError);
  EXPECT_THROW(tokenize("SELECT @"), DbError);
  EXPECT_THROW(tokenize("12abc"), DbError);
}
