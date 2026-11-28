#include <gtest/gtest.h>

#include "minicol/common/error.hpp"
#include "minicol/common/schema.hpp"
#include "minicol/common/string_util.hpp"
#include "minicol/common/types.hpp"

using namespace minicol;

TEST(Types, ToStringAndParse) {
  EXPECT_STREQ(to_string(DataType::INT64), "INT64");
  EXPECT_STREQ(to_string(DataType::STRING), "STRING");
  EXPECT_EQ(data_type_from_string("int64"), DataType::INT64);
  EXPECT_EQ(data_type_from_string("BIGINT"), DataType::INT64);
  EXPECT_EQ(data_type_from_string(" Double "), DataType::FLOAT64);
  EXPECT_EQ(data_type_from_string("bool"), DataType::BOOLEAN);
  EXPECT_EQ(data_type_from_string("varchar"), DataType::STRING);
  EXPECT_EQ(data_type_from_string("decimal"), std::nullopt);
}

TEST(Types, TypeTagsMatchFormat) {
  EXPECT_EQ(static_cast<int>(DataType::INT64), 1);
  EXPECT_EQ(static_cast<int>(DataType::FLOAT64), 2);
  EXPECT_EQ(static_cast<int>(DataType::BOOLEAN), 3);
  EXPECT_EQ(static_cast<int>(DataType::STRING), 4);
  EXPECT_FALSE(is_valid_type_tag(0));
  EXPECT_TRUE(is_valid_type_tag(4));
  EXPECT_FALSE(is_valid_type_tag(5));
}

TEST(Types, ValueNullIsDistinct) {
  Value null;
  EXPECT_TRUE(is_null(null));
  EXPECT_FALSE(is_null(Value{int64_t{0}}));
  EXPECT_FALSE(is_null(Value{false}));
  EXPECT_FALSE(is_null(Value{std::string()}));
  EXPECT_THROW(value_type(null), TypeError);
  EXPECT_EQ(value_type(Value{1.5}), DataType::FLOAT64);
  EXPECT_EQ(value_type(Value{std::string("a")}), DataType::STRING);
}

TEST(Types, StringLiteralBecomesStringNotBool) {
  Value v = std::string("hello");
  EXPECT_EQ(value_type(v), DataType::STRING);
}

TEST(Types, ValueToString) {
  EXPECT_EQ(value_to_string(Value{}), "NULL");
  EXPECT_EQ(value_to_string(Value{int64_t{-5}}), "-5");
  EXPECT_EQ(value_to_string(Value{true}), "true");
  EXPECT_EQ(value_to_string(Value{false}), "false");
  EXPECT_EQ(value_to_string(Value{1.5}), "1.5");
  EXPECT_EQ(value_to_string(Value{3.0}), "3.0");
  EXPECT_EQ(value_to_string(Value{std::string("x")}), "x");
}

TEST(Schema, LookupIsCaseInsensitive) {
  Schema s({{"Region", DataType::STRING}, {"amount", DataType::FLOAT64}});
  EXPECT_EQ(s.size(), 2u);
  EXPECT_EQ(s.find("region"), 0u);
  EXPECT_EQ(s.find("AMOUNT"), 1u);
  EXPECT_EQ(s.find("missing"), std::nullopt);
}

TEST(Schema, RejectsDuplicateOrEmptyNames) {
  EXPECT_THROW(Schema({{"a", DataType::INT64}, {"A", DataType::STRING}}), MinicolError);
  EXPECT_THROW(Schema({{"", DataType::INT64}}), MinicolError);
}

TEST(Schema, ParseSpec) {
  Schema s = Schema::parse("id:int64, name:string,ok:bool,x:double");
  ASSERT_EQ(s.size(), 4u);
  EXPECT_EQ(s.column(0).type, DataType::INT64);
  EXPECT_EQ(s.column(1).name, "name");
  EXPECT_EQ(s.column(2).type, DataType::BOOLEAN);
  EXPECT_EQ(s.column(3).type, DataType::FLOAT64);
  EXPECT_EQ(s.to_string(), "id:INT64, name:STRING, ok:BOOLEAN, x:FLOAT64");
  EXPECT_THROW(Schema::parse("id"), MinicolError);
  EXPECT_THROW(Schema::parse("id:decimal"), MinicolError);
}

TEST(StringUtil, Helpers) {
  EXPECT_EQ(to_lower("AbC"), "abc");
  EXPECT_EQ(to_upper("AbC"), "ABC");
  EXPECT_TRUE(iequals("Select", "SELECT"));
  EXPECT_FALSE(iequals("a", "ab"));
  EXPECT_EQ(trim("  x y \t"), "x y");
  auto parts = split("a,,b", ',');
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(parts[1], "");
}
