// Tests of the small input helpers of the GUI, on real widgets drawn off-screen (no window appears).
#include <QApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLocale>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "DecimalKeys.h"
#include "GrayScaleBar.h"
#include "ParamHint.h"
#include "QuickActions.h"
#include "Theme.h"
#include "Lang.h"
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

// Gray Scale Level as in CHITUBOX: the least light is one of the levels 1..8, picked by dragging or by its number.
TEST(gray_scale_bar_snaps_the_least_light_to_the_levels) {
  CHECK(GrayScaleBar::levelValue(1) == 0 && GrayScaleBar::levelValue(2) == 31 && GrayScaleBar::levelValue(6) == 159 &&
        GrayScaleBar::levelValue(8) == 223);
  for (int k = 1; k <= 8; ++k) CHECK(GrayScaleBar::levelOf(GrayScaleBar::levelValue(k)) == k);
  GrayScaleBar bar;
  bar.resize(300, 100);
  bar.setValues(100, 255);
  const double left = 12, width = 300 - 2 * 12;  // the bar inside its side margins
  auto press = [&](double x, double y) {
    QMouseEvent e(QEvent::MouseButtonPress, QPointF(x, y), bar.mapToGlobal(QPointF(x, y)), Qt::LeftButton,
                  Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&bar, &e);
  };
  press(left + width * 150 / 255, 30);  // on the bar near the least handle: the nearest level, 6
  CHECK(bar.from() == 159 && bar.to() == 255);
  press(left + width * 63 / 255, 9);  // on the number 3
  CHECK(bar.from() == 63 && bar.to() == 255);
}

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  lang::load("ru", RS_DATA_DIR "/lang");  // the checks look for names inside the messages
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

// A theme file: what is left out comes from the base; anything wrong leaves the colours as they were and says what it is.
TEST(theme_file_is_read_or_refused_whole) {
  theme::Colors c = theme::dark();
  QString error;
  CHECK(theme::parse(R"({"base": "oled", "colors": {"accent": "#E0457b"}})", c, error));
  CHECK(error.isEmpty());
  CHECK(c[theme::Accent] == QColor("#e0457b"));
  CHECK(c[theme::Window] == QColor("#000000"));
  CHECK(theme::parse(R"({"colors": {}})", c, error));  // no base: the dark theme
  CHECK(c == theme::dark());

  const theme::Colors before = *theme::builtin("light");
  const struct {
    const char* json;
    const char* says;
  } bad[] = {
      {R"({"colors": {"window": )", "JSON"},                          // cut short
      {"", "JSON"},
      {"[1, 2]", "JSON"},
      {R"({"base": "pink", "colors": {}})", "base"},
      {R"({"base": 5, "colors": {}})", "base"},
      {R"({"base": "dark"})", "colors"},
      {R"({"colors": ["#ffffff"]})", "colors"},
      {R"({"colors": {"windw": "#ffffff"}})", "windw"},               // a misspelt name is not passed over
      {R"({"colors": {"text": "#ffffff", "window": "white"}})", "window"},
      {R"({"colors": {"window": "#fff"}})", "window"},
      {R"({"colors": {"window": "#80ffffff"}})", "window"},
      {R"({"colors": {"window": 255}})", "window"}};
  for (const auto& b : bad) {
    theme::Colors got = before;
    error.clear();
    CHECK(!theme::parse(b.json, got, error));
    CHECK(got == before);
    CHECK(error.contains(b.says));
  }
  theme::Colors got = before;
  error.clear();
  CHECK(!theme::loadFile("no/such/theme.json", got, error));
  CHECK(got == before && error.contains("theme.json"));
}

TEST(theme_sample_file_gives_the_same_theme_back) {
  for (const theme::Builtin& b : theme::builtins()) {
    theme::Colors c;
    QString error;
    CHECK(theme::parse(theme::toJson(b.colors), c, error) && c == b.colors);
  }
}

// The dark theme shows every shade exactly as it is written in the code; what lies on the accent can be read.
TEST(theme_shades) {
  for (int v = 0; v < 256; ++v)
    for (const QColor& c : {QColor(v, v, v), QColor(v, std::min(255, v + 5), std::min(255, v + 12), 190)}) CHECK(theme::neutral(c) == c);
  theme::Colors& now = theme::state().colors;
  CHECK(!theme::fill(kStyleSheet).contains('~') && !theme::fill(kStyleSheet).contains('@'));
  for (const theme::Builtin& b : theme::builtins()) {
    now = b.colors;
    for (int i = theme::Bar; i <= theme::Strong; ++i) CHECK(theme::neutral(theme::dark()[i]) == b.colors[i]);
    CHECK(theme::contrast(theme::color(theme::Text), theme::color(theme::Panel)) > 7);
    CHECK(theme::contrast(theme::signal(QColor("#4cc38a")), theme::color(theme::Window)) > 4.4);
    for (const char* accent : {"#1a8cff", "#ffe14d", "#ffffff", "#102040", "#e0457b"}) {
      now[theme::Accent] = QColor(accent);
      CHECK(theme::contrast(theme::onAccent(), now[theme::Accent]) >= 3);
    }
  }
  now = theme::dark();
}

// The hints of the parameters: every key the program attaches has a description and draws a window.
// RS_HINT_SHOTS=<folder> saves them as pictures, to look at.
TEST(every_parameter_hint_draws) {
  const char* keys[] = {"exposure", "pwm", "waitAfterCure", "waitAfterLift", "waitBeforeCure", "lightOffDelay",
                        "waitMode", "liftHeight", "liftSpeed", "liftHeight2", "liftSpeed2", "retractSpeed",
                        "retractSpeed2", "layerH", "bottomLayers", "transition", "transitionExclusive", "aa",
                        "grayLevel", "penetration", "contactD", "tipLength", "breakD", "columnD", "baseD", "baseH",
                        "coneH", "coneStart", "baseTipContactD", "baseTipLength", "island0Spacing", "island1From",
                        "island1Spacing", "island2From", "island2Spacing", "ignoreOverhangUnder", "overhangMinArea",
                        "overhang0Spacing", "overhang1From", "overhang1Spacing", "overhang2From", "overhang2Spacing",
                        "stabilizationDensity", "stabilizationMinArea", "stabilizationAngle", "searchGround",
                        "islands", "overhangs", "stabilization", "onlyOnGround", "lift", "rowStep", "braceStep",
                        "braceCross", "raftThickness", "raftMargin", "secondary", "secondaryAngle",
                        "secondary0Spacing", "secondary1Spacing", "secondary2Spacing", "secondary1From", "secondary2From"};
  const QString dir = qEnvironmentVariable("RS_HINT_SHOTS");
  if (!dir.isEmpty()) qApp->setStyleSheet(theme::styleSheet());  // the pictures as the program draws them
  const paramhint::Values size = {{"contactD", 0.3}, {"tipLength", 2}, {"columnD", 1.2}, {"breakD", 0.6}, {"baseD", 5}};
  for (const char* key : keys) {
    CHECK(paramhint::known(key));
    const QImage img = paramhint::render(key, 0.3, size);
    CHECK(!img.isNull() && img.width() > 100);
    if (!dir.isEmpty()) img.save(dir + "/" + key + ".png");
  }
  CHECK(!paramhint::known("no such key"));
}
