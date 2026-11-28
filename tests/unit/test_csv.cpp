#include <gtest/gtest.h>

#include <sstream>

#include "minicol/common/error.hpp"
#include "minicol/ingestion/csv_importer.hpp"
#include "minicol/ingestion/csv_reader.hpp"
#include "minicol/ingestion/value_parser.hpp"
#include "minicol/storage/mcol_reader.hpp"
#include "test_util.hpp"

using namespace minicol;
using minicol_test::TempDir;
using minicol_test::write_text_file;

namespace {
std::vector<std::vector<CsvField>> parse_all(const std::string& text, char delim = ',') {
  std::istringstream in(text);
  CsvParser p(in, delim);
  std::vector<std::vector<CsvField>> out;
  std::vector<CsvField> rec;
  while (p.read_record(rec)) out.push_back(rec);
  return out;
}
}  // namespace

// ---- scalar parsers -----------------------------------------------------------------------

TEST(ValueParser, Int64) {
  int64_t v = 0;
  EXPECT_TRUE(parse_int64("42", v));
  EXPECT_EQ(v, 42);
  EXPECT_TRUE(parse_int64("-7", v));
  EXPECT_EQ(v, -7);
  EXPECT_TRUE(parse_int64("+9", v));
  EXPECT_EQ(v, 9);
  EXPECT_TRUE(parse_int64("  12  ", v));
  EXPECT_EQ(v, 12);
  EXPECT_TRUE(parse_int64("9223372036854775807", v));
  EXPECT_EQ(v, INT64_MAX);
  EXPECT_TRUE(parse_int64("-9223372036854775808", v));
  EXPECT_EQ(v, INT64_MIN);
  EXPECT_FALSE(parse_int64("9223372036854775808", v));  // overflow
  EXPECT_FALSE(parse_int64("", v));
  EXPECT_FALSE(parse_int64("-", v));
  EXPECT_FALSE(parse_int64("1.5", v));
  EXPECT_FALSE(parse_int64("12abc", v));
  EXPECT_FALSE(parse_int64("1e3", v));
  EXPECT_FALSE(parse_int64("+-5", v));
}

TEST(ValueParser, Float64) {
  double d = 0;
  EXPECT_TRUE(parse_float64("3.25", d));
  EXPECT_DOUBLE_EQ(d, 3.25);
  EXPECT_TRUE(parse_float64("-1e3", d));
  EXPECT_DOUBLE_EQ(d, -1000.0);
  EXPECT_TRUE(parse_float64("42", d));
  EXPECT_DOUBLE_EQ(d, 42.0);
  EXPECT_TRUE(parse_float64(".5", d));
  EXPECT_DOUBLE_EQ(d, 0.5);
  EXPECT_TRUE(parse_float64("+2.5E-1", d));
  EXPECT_DOUBLE_EQ(d, 0.25);
  EXPECT_FALSE(parse_float64("nan", d));
  EXPECT_FALSE(parse_float64("inf", d));
  EXPECT_FALSE(parse_float64("-infinity", d));
  EXPECT_FALSE(parse_float64("1e999", d));  // out of range
  EXPECT_FALSE(parse_float64("1.2.3", d));
  EXPECT_FALSE(parse_float64("abc", d));
  EXPECT_FALSE(parse_float64("0x10", d));
  EXPECT_FALSE(parse_float64("", d));
  EXPECT_FALSE(parse_float64("-", d));
}

TEST(ValueParser, Bool) {
  bool b = false;
  EXPECT_TRUE(parse_bool("true", b));
  EXPECT_TRUE(b);
  EXPECT_TRUE(parse_bool("FALSE", b));
  EXPECT_FALSE(b);
  EXPECT_TRUE(parse_bool(" True ", b));
  EXPECT_TRUE(b);
  EXPECT_FALSE(parse_bool("1", b));
  EXPECT_FALSE(parse_bool("yes", b));
  EXPECT_FALSE(parse_bool("", b));
}

// ---- CSV tokenizer ------------------------------------------------------------------------

TEST(CsvParser, SimpleRecords) {
  auto recs = parse_all("a,b,c\n1,2,3\n");
  ASSERT_EQ(recs.size(), 2u);
  ASSERT_EQ(recs[0].size(), 3u);
  EXPECT_EQ(recs[0][0].text, "a");
  EXPECT_EQ(recs[1][2].text, "3");
  EXPECT_FALSE(recs[1][2].quoted);
}

TEST(CsvParser, QuotedFieldsWithCommasQuotesAndNewlines) {
  auto recs = parse_all("\"hello, world\",\"say \"\"hi\"\"\",\"line1\nline2\"\n");
  ASSERT_EQ(recs.size(), 1u);
  ASSERT_EQ(recs[0].size(), 3u);
  EXPECT_EQ(recs[0][0].text, "hello, world");
  EXPECT_TRUE(recs[0][0].quoted);
  EXPECT_EQ(recs[0][1].text, "say \"hi\"");
  EXPECT_EQ(recs[0][2].text, "line1\nline2");
}

TEST(CsvParser, EmptyFieldsAndQuotedEmpty) {
  auto recs = parse_all("a,,\"\",\n");
  ASSERT_EQ(recs.size(), 1u);
  ASSERT_EQ(recs[0].size(), 4u);
  EXPECT_EQ(recs[0][1].text, "");
  EXPECT_FALSE(recs[0][1].quoted);
  EXPECT_EQ(recs[0][2].text, "");
  EXPECT_TRUE(recs[0][2].quoted);
  EXPECT_EQ(recs[0][3].text, "");
  EXPECT_FALSE(recs[0][3].quoted);
}

TEST(CsvParser, LineEndingsAndMissingFinalNewline) {
  auto crlf = parse_all("a,b\r\n1,2\r\n3,4");
  ASSERT_EQ(crlf.size(), 3u);
  EXPECT_EQ(crlf[2][1].text, "4");
  auto cr = parse_all("a,b\r1,2\r");
  ASSERT_EQ(cr.size(), 2u);
}

TEST(CsvParser, BlankLinesAreSkipped) {
  auto recs = parse_all("\n\na,b\n\n1,2\n\n");
  EXPECT_EQ(recs.size(), 2u);
}

TEST(CsvParser, CustomDelimiter) {
  auto recs = parse_all("a;b\n1;\"x;y\"\n", ';');
  ASSERT_EQ(recs.size(), 2u);
  EXPECT_EQ(recs[1][1].text, "x;y");
}

TEST(CsvParser, MalformedInputThrows) {
  EXPECT_THROW(parse_all("\"unterminated,1\n"), CsvError);
  EXPECT_THROW(parse_all("ab\"cd,1\n"), CsvError);
  EXPECT_THROW(parse_all("\"ab\"cd,1\n"), CsvError);
}

TEST(CsvParser, TracksRecordLine) {
  std::istringstream in("h1,h2\n\"a\nb\",2\nx,y\n");
  CsvParser p(in);
  std::vector<CsvField> rec;
  ASSERT_TRUE(p.read_record(rec));
  EXPECT_EQ(p.record_line(), 1u);
  ASSERT_TRUE(p.read_record(rec));
  EXPECT_EQ(p.record_line(), 2u);
  ASSERT_TRUE(p.read_record(rec));
  EXPECT_EQ(p.record_line(), 4u);  // the quoted newline consumed line 3
}

TEST(CsvParser, LargerThanBuffer) {
  std::string big;
  for (int i = 0; i < 20000; ++i) big += std::to_string(i) + ",value" + std::to_string(i) + "\n";
  auto recs = parse_all(big);
  ASSERT_EQ(recs.size(), 20000u);
  EXPECT_EQ(recs[19999][1].text, "value19999");
}

// ---- schema inference & import --------------------------------------------------------------

TEST(CsvImport, InfersTypes) {
  TempDir dir;
  write_text_file(dir.file("t.csv"),
                  "i,f,b,s,mixed,allnull\n"
                  "1,1.5,true,hello,1,\n"
                  "2,2,FALSE,\"a,b\",x,NULL\n"
                  "-3,,,,2.5,null\n");
  Schema s = infer_csv_schema(dir.file("t.csv"), CsvOptions{});
  ASSERT_EQ(s.size(), 6u);
  EXPECT_EQ(s.column(0).type, DataType::INT64);
  EXPECT_EQ(s.column(1).type, DataType::FLOAT64);  // 1.5, 2 -> float
  EXPECT_EQ(s.column(2).type, DataType::BOOLEAN);
  EXPECT_EQ(s.column(3).type, DataType::STRING);
  EXPECT_EQ(s.column(4).type, DataType::STRING);  // 1, x, 2.5
  EXPECT_EQ(s.column(5).type, DataType::STRING);  // only NULLs
}

TEST(CsvImport, RoundTripKeepsValuesAndNulls) {
  TempDir dir;
  write_text_file(dir.file("t.csv"),
                  "id,price,ok,name\n"
                  "1,9.5,true,apple\n"
                  "2,,false,\"o\"\"neil, jr\"\n"
                  "3,7.25,,\n"
                  "4,1e2,true,\"\"\n");
  CsvOptions opt;
  opt.row_group_size = 3;
  ImportSummary sum = import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt);
  EXPECT_EQ(sum.rows, 4u);
  EXPECT_EQ(sum.row_groups, 2u);
  EXPECT_TRUE(sum.schema_was_inferred);
  EXPECT_GT(sum.file_bytes, 0u);

  McolReader r(dir.file("t.mcol"));
  ASSERT_EQ(r.row_group_count(), 2u);
  EXPECT_EQ(r.row_count(), 4u);
  DataChunk g0 = r.read_row_group(0, {0, 1, 2, 3});
  ASSERT_EQ(g0.size(), 3u);
  EXPECT_EQ(g0.column(0).get(2), Value{int64_t{3}});
  EXPECT_DOUBLE_EQ(std::get<double>(g0.column(1).get(0)), 9.5);
  EXPECT_TRUE(g0.column(1).is_null(1));
  EXPECT_EQ(g0.column(2).get(1), Value{false});
  EXPECT_TRUE(g0.column(2).is_null(2));
  EXPECT_EQ(g0.column(3).get(1), Value{std::string("o\"neil, jr")});
  EXPECT_TRUE(g0.column(3).is_null(2));  // unquoted empty -> NULL
  DataChunk g1 = r.read_row_group(1, {3, 1});
  ASSERT_EQ(g1.size(), 1u);
  EXPECT_EQ(g1.column(0).get(0), Value{std::string("")});  // quoted empty -> empty string
  EXPECT_DOUBLE_EQ(std::get<double>(g1.column(1).get(0)), 100.0);
}

TEST(CsvImport, ExplicitSchemaOverridesInference) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "a,b\n1,2\n3,4\n");
  CsvOptions opt;
  opt.schema = Schema::parse("x:string,y:float64");
  ImportSummary sum = import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt);
  EXPECT_FALSE(sum.schema_was_inferred);
  McolReader r(dir.file("t.mcol"));
  EXPECT_EQ(r.schema().column(0).name, "x");
  EXPECT_EQ(r.schema().column(0).type, DataType::STRING);
  EXPECT_EQ(r.read_column_chunk(0, 0).get(0), Value{std::string("1")});
  EXPECT_DOUBLE_EQ(std::get<double>(r.read_column_chunk(0, 1).get(1)), 4.0);
}

TEST(CsvImport, ExplicitSchemaTypeErrorReportsLineAndColumn) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "a,b\n1,2\n3,oops\n");
  CsvOptions opt;
  opt.schema = Schema::parse("a:int64,b:int64");
  try {
    import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt);
    FAIL() << "expected CsvError";
  } catch (const CsvError& e) {
    const std::string msg = e.what();
    EXPECT_NE(msg.find("line 3"), std::string::npos) << msg;
    EXPECT_NE(msg.find("'b'"), std::string::npos) << msg;
    EXPECT_NE(msg.find("oops"), std::string::npos) << msg;
  }
  EXPECT_FALSE(std::filesystem::exists(dir.file("t.mcol"))) << "failed import left an output file";
  EXPECT_FALSE(std::filesystem::exists(dir.file("t.mcol.tmp"))) << "failed import left a temp file";
}

TEST(CsvImport, WrongFieldCountIsAnError) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "a,b,c\n1,2,3\n4,5\n");
  try {
    import_csv(dir.file("t.csv"), dir.file("t.mcol"), CsvOptions{});
    FAIL() << "expected CsvError";
  } catch (const CsvError& e) {
    EXPECT_NE(std::string(e.what()).find("line 3"), std::string::npos) << e.what();
    EXPECT_NE(std::string(e.what()).find("expected 3 fields"), std::string::npos) << e.what();
  }
}

TEST(CsvImport, ExplicitSchemaColumnCountMismatch) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "a,b\n1,2\n");
  CsvOptions opt;
  opt.schema = Schema::parse("a:int64");
  EXPECT_THROW(import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt), CsvError);
}

TEST(CsvImport, HeaderProblems) {
  TempDir dir;
  write_text_file(dir.file("dup.csv"), "a,A\n1,2\n");
  EXPECT_THROW(import_csv(dir.file("dup.csv"), dir.file("o.mcol"), CsvOptions{}), CsvError);
  write_text_file(dir.file("empty_name.csv"), "a,\n1,2\n");
  EXPECT_THROW(import_csv(dir.file("empty_name.csv"), dir.file("o.mcol"), CsvOptions{}), CsvError);
  write_text_file(dir.file("empty.csv"), "");
  EXPECT_THROW(import_csv(dir.file("empty.csv"), dir.file("o.mcol"), CsvOptions{}), CsvError);
  EXPECT_THROW(import_csv(dir.file("missing.csv"), dir.file("o.mcol"), CsvOptions{}), IoError);
}

TEST(CsvImport, NoHeaderOption) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "1,x\n2,y\n");
  CsvOptions opt;
  opt.has_header = false;
  ImportSummary sum = import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt);
  EXPECT_EQ(sum.rows, 2u);
  EXPECT_EQ(sum.schema.column(0).name, "column1");
  EXPECT_EQ(sum.schema.column(0).type, DataType::INT64);
}

TEST(CsvImport, HeaderOnlyFileGivesZeroRowGroups) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "a,b\n");
  ImportSummary sum = import_csv(dir.file("t.csv"), dir.file("t.mcol"), CsvOptions{});
  EXPECT_EQ(sum.rows, 0u);
  EXPECT_EQ(sum.row_groups, 0u);
  McolReader r(dir.file("t.mcol"));
  EXPECT_EQ(r.row_group_count(), 0u);
  EXPECT_EQ(r.schema().size(), 2u);
}

TEST(CsvImport, RowGroupSizeIsRespectedAndBounded) {
  TempDir dir;
  std::string csv = "id,v\n";
  for (int i = 0; i < 1000; ++i) csv += std::to_string(i) + "," + std::to_string(i * 2) + "\n";
  write_text_file(dir.file("t.csv"), csv);
  CsvOptions opt;
  opt.row_group_size = 128;
  ImportSummary sum = import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt);
  EXPECT_EQ(sum.rows, 1000u);
  EXPECT_EQ(sum.row_groups, 8u);  // 7 x 128 + 104
  McolReader r(dir.file("t.mcol"));
  EXPECT_EQ(r.metadata().row_groups[0].row_count, 128u);
  EXPECT_EQ(r.metadata().row_groups[7].row_count, 104u);
  EXPECT_THROW(
      [&] {
        CsvOptions bad;
        bad.row_group_size = 0;
        import_csv(dir.file("t.csv"), dir.file("x.mcol"), bad);
      }(),
      MinicolError);
}

TEST(CsvImport, CustomNullTokens) {
  TempDir dir;
  write_text_file(dir.file("t.csv"), "a\n1\nNA\n3\n");
  CsvOptions opt;
  opt.null_tokens = {"NA"};
  import_csv(dir.file("t.csv"), dir.file("t.mcol"), opt);
  McolReader r(dir.file("t.mcol"));
  EXPECT_EQ(r.schema().column(0).type, DataType::INT64);
  auto col = r.read_column_chunk(0, 0);
  EXPECT_TRUE(col.is_null(1));
  EXPECT_EQ(col.get(2), Value{int64_t{3}});
}
