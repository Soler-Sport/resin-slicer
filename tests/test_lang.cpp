// The interface texts: data/lang/*.json against the keys written in app/.
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>

#include "Lang.h"
#include "test_main.h"

namespace {

const QString kLangDir = RS_DATA_DIR "/lang";

void report(const char* what, const QString& where) { std::printf("    %s: %s\n", what, qPrintable(where)); }

struct Literals {
  QSet<QString> all, commands;  // every string; the ids of commands, which look like keys
  QStringList calls;            // the ones passed straight to u8() / lang::tr()
};

// The string literals of app/ (comments and characters are skipped).
Literals readCode() {
  static const QRegularExpression token(R"re(//[^\n]*|/\*.*?\*/|R"(\w*)\(.*?\)\1"|"((?:\\.|[^"\\\n])*)"|'(?:\\.|[^'\\\n])+')re",
                                        QRegularExpression::DotMatchesEverythingOption);
  static const QRegularExpression call(R"re((\bu8|lang::tr)\(\s*$)re"), command(R"re(\baddCmd\(\w+, \w+, $)re");
  Literals r;
  for (const QFileInfo& fi : QDir(RS_APP_DIR).entryInfoList({"*.cpp", "*.h"}, QDir::Files)) {
    QFile f(fi.filePath());
    if (!f.open(QIODevice::ReadOnly)) continue;
    const QString s = QString::fromUtf8(f.readAll());
    for (auto it = token.globalMatch(s); it.hasNext();) {
      const auto m = it.next();
      if (!m.hasCaptured(2)) continue;
      const QString before = s.mid(qMax(0, m.capturedStart() - 60), qMin(60, m.capturedStart()));
      r.all << m.captured(2);
      if (call.match(before).hasMatch()) r.calls << m.captured(2);
      if (command.match(before).hasMatch()) r.commands << m.captured(2);
    }
  }
  return r;
}

QStringList placeholders(const QString& text) {
  static const QRegularExpression mark("%\\d+");
  QSet<QString> r;
  for (auto it = mark.globalMatch(text); it.hasNext();) r << it.next().captured();
  QStringList l = r.values();
  l.sort();
  return l;
}

}  // namespace

TEST(languages_have_the_same_keys_and_placeholders) {
  const auto ru = lang::readFile(kLangDir + "/ru.json"), en = lang::readFile(kLangDir + "/en.json");
  CHECK(!ru.isEmpty() && !en.isEmpty());
  for (auto it = ru.begin(); it != ru.end(); ++it) {
    if (!en.contains(it.key())) report("not in en.json", it.key());
    else if (placeholders(*it) != placeholders(en[it.key()])) report("%1, %2… differ", it.key());
    else continue;
    CHECK(false);
  }
  for (auto it = en.begin(); it != en.end(); ++it)
    if (!ru.contains(it.key())) {
      report("not in ru.json", it.key());
      CHECK(false);
    }
}

TEST(code_and_language_files_agree) {
  const auto en = lang::readFile(kLangDir + "/en.json");
  const Literals code = readCode();
  CHECK(code.calls.size() > 500);  // the sources were found and read
  for (const QString& key : code.calls)
    if (!en.contains(key)) {
      report("u8() / lang::tr() of an unknown key", key);
      CHECK(false);
    }
  // Keys kept in tables: any string shaped like one, of a section of the file, is a key or the id of a command.
  static const QRegularExpression shape("^[a-z]\\w*(\\.\\w+)+$"), cyrillic("[а-яА-ЯёЁ]");
  // the commands whose id is not written in the addCmd() call, and file names
  static const QSet<QString> notKeys = {"model.union", "model.subtract", "model.intersect", "printer.select",
                                        "view.shade.standard", "view.shade.edges", "view.shade.wire",
                                        "view.shade.overhangs", "shortcuts.json", "printers.json", "lychee.lyx",
                                        "export.lys", "theme.json"};
  QSet<QString> sections;
  for (auto it = en.begin(); it != en.end(); ++it) sections << it.key().section('.', 0, 0);
  for (const QString& s : code.all) {
    if (cyrillic.match(s).hasMatch()) report("Russian text in the code, give it a key", s);
    else if (shape.match(s).hasMatch() && sections.contains(s.section('.', 0, 0)) && !en.contains(s) &&
             !code.commands.contains(s) && !notKeys.contains(s))
      report("neither a key nor a command (a command or a file: add it to notKeys)", s);
    else continue;
    CHECK(false);
  }
  for (auto it = en.begin(); it != en.end(); ++it)
    if (!code.all.contains(it.key())) {
      report("unused key", it.key());
      CHECK(false);
    }
}

TEST(missing_texts_fall_back_to_english_then_to_the_key) {
  QTemporaryDir dir;
  auto write = [&](const char* name, const char* json) {
    QFile f(dir.filePath(name));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(json) > 0);
  };
  write("en.json", R"({"lang.name": "English", "a.b": "one", "a.c": "two"})");
  write("de.json", R"({"lang.name": "Deutsch", "a.b": "eins"})");
  CHECK(lang::load("de", dir.path()) && lang::code() == "de");
  CHECK(lang::tr("a.b") == "eins" && lang::tr("a.c") == "two" && lang::tr("a.d") == "a.d");
  const auto all = lang::available();
  CHECK(all.size() == 2 && all[0] == std::pair(QString("en"), QString("English")) && all[1].second == "Deutsch");
  CHECK(!lang::load("fr", dir.path()) && lang::code() == "en" && lang::tr("a.b") == "one");
}

int main() {
  int ran = 0;
  for (const TestCase& t : testRegistry()) {
    const int before = testFailures();
    std::printf("[ RUN  ] %s\n", t.name);
    t.fn();
    std::printf("[ %s ] %s\n", testFailures() == before ? " OK " : "FAIL", t.name);
    ++ran;
  }
  std::printf("%d tests, %d failed check(s)\n", ran, testFailures());
  return testFailures() ? 1 : 0;
}
