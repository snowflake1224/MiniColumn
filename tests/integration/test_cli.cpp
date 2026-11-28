#include <gtest/gtest.h>
#include <sys/wait.h>

#include <array>
#include <cstdio>

#include "test_util.hpp"

using minicol_test::TempDir;

namespace {

struct Run {
  int status = -1;
  std::string out;
};

std::string shell_quote(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'')
      out += "'\\''";
    else
      out += c;
  }
  out += "'";
  return out;
}

Run run_cli(const std::string& args) {
  const std::string cmd = shell_quote(MINICOL_CLI_PATH) + " " + args + " 2>&1";
  Run r;
  FILE* p = popen(cmd.c_str(), "r");
  if (!p) return r;
  std::array<char, 4096> buf;
  size_t n;
  while ((n = fread(buf.data(), 1, buf.size(), p)) > 0) r.out.append(buf.data(), n);
  const int rc = pclose(p);
  r.status = WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
  return r;
}

const char* kCsv =
    "id,region,amount,ok\n"
    "1,north,10.5,true\n"
    "2,\"south, far\",20,false\n"
    "3,north,,true\n"
    "4,\"say \"\"hi\"\"\",5.25,\n"
    "5,north,1,false\n";

}  // namespace

TEST(Cli, ImportQueryExplainRoundTrip) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.csv"), kCsv);
  const std::string csv = dir.file("t.csv").string(), mcol = dir.file("t.mcol").string();

  auto imp = run_cli("import " + csv + " --output " + mcol + " --row-group-size 2");
  ASSERT_EQ(imp.status, 0) << imp.out;
  EXPECT_NE(imp.out.find("rows imported : 5"), std::string::npos) << imp.out;
  EXPECT_NE(imp.out.find("id:INT64"), std::string::npos) << imp.out;
  EXPECT_NE(imp.out.find("row groups    : 3"), std::string::npos) << imp.out;

  auto q = run_cli("query " + mcol +
                   " \"SELECT region, SUM(amount) AS s, COUNT(*) AS n FROM t GROUP BY region ORDER "
                   "BY n DESC, s\"");
  EXPECT_NE(q.status, 0);  // two ORDER BY columns are rejected with a clear message
  EXPECT_NE(q.out.find("single column"), std::string::npos) << q.out;

  auto q2 = run_cli("query " + mcol +
                    " \"SELECT region, SUM(amount) AS s FROM t GROUP BY region ORDER BY s DESC\" "
                    "--format csv --threads 2");
  ASSERT_EQ(q2.status, 0) << q2.out;
  EXPECT_EQ(q2.out, "region,s\n\"south, far\",20.0\nnorth,11.5\n\"say \"\"hi\"\"\",5.25\n");
}

TEST(Cli, CsvOutputQuotesAndNulls) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.csv"), kCsv);
  const std::string mcol = dir.file("t.mcol").string();
  ASSERT_EQ(run_cli("import " + dir.file("t.csv").string() + " --output " + mcol).status, 0);
  auto r = run_cli("query " + mcol +
                   " \"SELECT id, region, amount FROM t WHERE id >= 3 ORDER BY id\" --format csv");
  ASSERT_EQ(r.status, 0) << r.out;
  EXPECT_EQ(r.out, "id,region,amount\n3,north,\n4,\"say \"\"hi\"\"\",5.25\n5,north,1.0\n");
}

TEST(Cli, JsonOutput) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.csv"), kCsv);
  const std::string mcol = dir.file("t.mcol").string();
  ASSERT_EQ(run_cli("import " + dir.file("t.csv").string() + " --output " + mcol).status, 0);
  auto r = run_cli("query " + mcol + " \"SELECT id, amount FROM t WHERE id = 3\" --format json");
  EXPECT_EQ(r.out, "{\"columns\":[\"id\",\"amount\"],\"rows\":[[3,null]]}\n");
}

TEST(Cli, ExplainAnalyzeMentionsMetrics) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.csv"), kCsv);
  const std::string mcol = dir.file("t.mcol").string();
  ASSERT_EQ(
      run_cli("import " + dir.file("t.csv").string() + " --output " + mcol + " --row-group-size 2")
          .status,
      0);
  auto r = run_cli(
      "explain " + mcol +
      " \"SELECT region, SUM(amount) FROM t WHERE id > 4 GROUP BY region\" --analyze --threads 2");
  ASSERT_EQ(r.status, 0) << r.out;
  for (const char* needle : {"predicate pushdown", "projection pushdown", "row-group pruning",
                             "rows read", "bytes read", "worker threads", "row groups"}) {
    EXPECT_NE(r.out.find(needle), std::string::npos) << needle;
  }
  auto plain = run_cli("explain " + mcol + " \"SELECT region FROM t\"");
  EXPECT_EQ(plain.status, 0);
  EXPECT_EQ(plain.out.find("bytes read"), std::string::npos);
}

TEST(Cli, ErrorsGiveMessagesAndNonZeroExit) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.csv"), kCsv);
  const std::string mcol = dir.file("t.mcol").string();
  ASSERT_EQ(run_cli("import " + dir.file("t.csv").string() + " --output " + mcol).status, 0);

  auto bad_sql = run_cli("query " + mcol + " \"SELEC id FROM t\"");
  EXPECT_EQ(bad_sql.status, 1);
  EXPECT_NE(bad_sql.out.find("error:"), std::string::npos);
  EXPECT_NE(bad_sql.out.find('^'), std::string::npos);

  auto unknown_col = run_cli("query " + mcol + " \"SELECT nope FROM t\"");
  EXPECT_EQ(unknown_col.status, 1);
  EXPECT_NE(unknown_col.out.find("unknown column 'nope'"), std::string::npos);

  EXPECT_EQ(run_cli("query " + dir.file("missing.mcol").string() + " \"SELECT id FROM t\"").status,
            1);
  EXPECT_EQ(run_cli("import " + dir.file("missing.csv").string() + " --output x.mcol").status, 1);
  EXPECT_EQ(run_cli("nonsense").status, 2);
  EXPECT_EQ(run_cli("query " + mcol + " \"SELECT id FROM t\" --threads zero").status, 1);

  minicol_test::write_text_file(dir.file("bad.csv"), "a,b\n1,2\n3\n");
  auto malformed = run_cli("import " + dir.file("bad.csv").string() + " --output " +
                           dir.file("bad.mcol").string());
  EXPECT_EQ(malformed.status, 1);
  EXPECT_NE(malformed.out.find("line 3"), std::string::npos) << malformed.out;
  EXPECT_FALSE(std::filesystem::exists(dir.file("bad.mcol")));  // no partial output left behind
}

TEST(Cli, ExplicitSchemaAndGenerateAndInfo) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.csv"), "a,b\n1,2\n3,4\n");
  const std::string mcol = dir.file("t.mcol").string();
  auto imp = run_cli("import " + dir.file("t.csv").string() + " --output " + mcol +
                     " --schema \"a:int64,b:float64\"");
  ASSERT_EQ(imp.status, 0) << imp.out;
  EXPECT_NE(imp.out.find("explicit schema"), std::string::npos);
  EXPECT_NE(run_cli("query " + mcol + " \"SELECT SUM(b) FROM t\"").out.find("6.0000"),
            std::string::npos);

  const std::string gen = dir.file("g.mcol").string();
  ASSERT_EQ(run_cli("generate --rows 5000 --output " + gen + " --row-group-size 1000").status, 0);
  auto info = run_cli("info " + gen);
  EXPECT_NE(info.out.find("row groups : 5"), std::string::npos) << info.out;
  EXPECT_NE(info.out.find("rows       : 5000"), std::string::npos) << info.out;
}
