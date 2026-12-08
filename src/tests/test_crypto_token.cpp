#include <doctest/doctest.h>

#include <string>

#include <mhpc/crypto_token.hpp>

TEST_CASE("tokens are 32-byte hex strings") {
  const mhpc::Result<std::string> first = mhpc::generate_token(32U);
  REQUIRE(first.has_value());
  CHECK(first->size() == 64U);
  for (const char raw : *first) {
    CHECK(((raw >= '0' && raw <= '9') || (raw >= 'a' && raw <= 'f')));
  }
}

TEST_CASE("tokens are unique") {
  const mhpc::Result<std::string> first = mhpc::generate_token(32U);
  const mhpc::Result<std::string> second = mhpc::generate_token(32U);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(*first != *second);
}

TEST_CASE("token comparison is exact and rejects empties") {
  const mhpc::Result<std::string> token = mhpc::generate_token(32U);
  REQUIRE(token.has_value());
  CHECK(mhpc::token_equals(*token, *token));
  CHECK(!mhpc::token_equals(*token, *token + "x"));
  CHECK(!mhpc::token_equals("", ""));
  CHECK(!mhpc::token_equals(*token, std::string(token->size(), '0')));
}

TEST_CASE("generate_token rejects zero length") {
  CHECK(!mhpc::generate_token(0U).has_value());
}
