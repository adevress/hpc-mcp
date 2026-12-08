#include <doctest/doctest.h>

#include <string>
#include <string_view>

#include <mhpc/json.hpp>

using mhpc::Json;

TEST_CASE("json parses scalars, arrays and objects") {
  const mhpc::Result<Json> object = mhpc::json_parse(R"({"a":1,"b":[true,null,"x"],"c":{"d":2.5}})");
  REQUIRE(object.has_value());
  CHECK(object->is_object());
  CHECK(object->int_at("a").value_or(0) == 1);
  REQUIRE(object->find("b") != nullptr);
  CHECK(object->find("b")->is_array());
  CHECK(object->find("b")->array_items().size() == 3U);
  CHECK(object->find("b")->array_items()[0].as_bool().value_or(false));
  CHECK(object->find("b")->array_items()[1].is_null());
  REQUIRE(object->find("c") != nullptr);
  CHECK(object->find("c")->find("d")->as_double().value_or(0.0) == doctest::Approx(2.5));
}

TEST_CASE("json round trips through dump") {
  const mhpc::Result<Json> parsed = mhpc::json_parse(R"({"name":"a\"b\n","n":-3,"ok":false})");
  REQUIRE(parsed.has_value());
  const std::string dumped = parsed->dump();
  const mhpc::Result<Json> reparsed = mhpc::json_parse(dumped);
  REQUIRE(reparsed.has_value());
  CHECK(reparsed->string_at("name").value_or("") == "a\"b\n");
  CHECK(reparsed->int_at("n").value_or(0) == -3);
  CHECK(!reparsed->bool_at("ok").value_or(true));
}

TEST_CASE("json builds objects and arrays") {
  Json object = Json::object();
  object.set("executor_id", Json::string("abc"));
  object.set("nodes", Json::integer(4));
  Json list = Json::array();
  list.push_back(Json::integer(1));
  list.push_back(Json::integer(2));
  object.set("ids", std::move(list));
  CHECK(object.dump() == R"({"executor_id":"abc","nodes":4,"ids":[1,2]})");
}

TEST_CASE("json rejects malformed input") {
  CHECK(!mhpc::json_parse("{not json").has_value());
  CHECK(!mhpc::json_parse("").has_value());
}

TEST_CASE("json escapes control characters") {
  Json value = Json::string(std::string{"a\tb\nc"});
  CHECK(value.dump() == "\"a\\tb\\nc\"");
}
