// Tests of the small input helpers of the GUI, on real widgets drawn off-screen (no window appears).
#include <QApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLocale>
#include <cmath>
#include <cstdio>

#include "DecimalKeys.h"
#include "QuickActions.h"
#include "test_main.h"

namespace {

void type(QWidget* w, const QString& text) {
  for (const QChar c : text) {
    const int key = c == '.' ? Qt::Key_Period : c == ',' ? Qt::Key_Comma : int(c.unicode());
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, QString(c));
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, QString(c));
    QApplication::sendEvent(w, &press);
    QApplication::sendEvent(w, &release);
  }
}

double typed(const QLocale& locale, const QString& text) {
  QDoubleSpinBox s;
  s.setLocale(locale);
  s.setDecimals(3);
  s.setRange(0, 100);
  s.show();
  s.selectAll();
  type(&s, text);
  return s.value();
}

}  // namespace

TEST(dot_and_comma_both_type_the_decimal_separator) {
  const QLocale ru(QLocale::Russian), en(QLocale::English);
  CHECK(std::abs(typed(ru, "0.05") - 0.05) < 1e-9);  // a dot in a Russian field
  CHECK(std::abs(typed(ru, "0,05") - 0.05) < 1e-9);
  CHECK(std::abs(typed(en, "0,05") - 0.05) < 1e-9);  // a comma in an English field
  CHECK(std::abs(typed(en, "12.5") - 12.5) < 1e-9);
}

// Quick action profiles: steps an older file does not know are put where they belong, and all the new settings are kept.
TEST(quick_profiles_gain_the_new_steps_in_their_places) {
  QuickProfile old;
  old.order = {"scale", "orient", "fill", "layout", "export", "save"};  // the six steps of an older version
  old.normalizeOrder();
  CHECK(old.order == QuickProfile::allSteps());
  CHECK(old.order.indexOf("hollow") == old.order.indexOf("layout") + 1);
  CHECK(old.order.indexOf("project") == old.order.indexOf("export") + 1);

  QuickProfile odd;
  odd.order = {"save", "bogus", "scale", "save"};  // unknown and repeated ids go, the rest is complete
  odd.normalizeOrder();
  CHECK(odd.order.size() == QuickProfile::allSteps().size());
  for (const QString& id : QuickProfile::allSteps()) CHECK(odd.order.count(id) == 1);
  CHECK(odd.order.indexOf("save") < odd.order.indexOf("scale"));  // the order the user gave is kept
}

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  if (!qEnvironmentVariableIsSet("RS_NO_DECIMAL_KEYS")) app.installEventFilter(new DecimalKeys(&app));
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
