#include "ParamHint.h"

#include <QEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <vector>

#include "Lang.h"
#include "SupportDiagram.h"
#include "ThemeColors.h"

namespace paramhint {
namespace {

constexpr int kW = 280, kH = 150;  // the animation
constexpr int kLoopMs = 3200;      // one loop of it
constexpr int kFrameMs = 33;
constexpr int kShowDelayMs = 350;  // the cursor passing over a field does not open it
constexpr int kHideDelayMs = 120;  // from a field to its label without a blink
constexpr double kPi = 3.14159265358979;

// the shades of the drawings, in the current theme
QColor accentC() { return theme::color(theme::Accent); }
QColor partC() { return theme::neutral(QColor(0x8a, 0x8f, 0x98)); }
QColor dimC() { return theme::neutral(QColor(0x4a, 0x4f, 0x56)); }
QColor textC() { return theme::neutral(QColor(0xaa, 0xb0, 0xb8)); }
QColor plateC() { return theme::neutral(QColor(0x9a, 0xa0, 0xa8)); }
QColor modelC() { return theme::neutral(QColor(0x6c, 0x72, 0x7a)); }
QColor bgC() { return theme::neutral(QColor(0x1c, 0x1c, 0x1c)); }
const QColor kResin(216, 166, 87, 60), kLight(0x9b, 0x7c, 0xff), kBottom(0xd8, 0x9a, 0x3c);

enum class Scene { None, Cycle, Layers, Gray, Support, Spacing, Angle, Braces, Raft };
// one layer of the print: the platform's moves and pauses, in their order
enum Phase { Cure, WaitCure, Lift1, Lift2, WaitLift, Ret1, Ret2, WaitBefore, kPhases };
enum Extra { NoExtra, Height, Speed, Bright };

struct Hint {
  const char* key;
  Scene scene;
  int focus;  // Cycle: a mask of phases; Layers: 0 thickness, 1 bottom, 2 transition; Braces, Raft: which number
  Extra extra;
  const char* title;
  const char* text;
};

constexpr int bit(Phase p) { return 1 << p; }

const char* const kIslandStep = "Расстояние между поддержками на острове этого размера: меньше шаг — больше поддержек.";
const char* const kOverhangStep = "Расстояние между поддержками на нависании этого размера: меньше шаг — больше поддержек.";

const std::vector<Hint>& hints() {
  static const std::vector<Hint> h = {
      // the print settings
      {"exposure", Scene::Cycle, bit(Cure), NoExtra, "Время засветки",
       "Сколько секунд экран светит под слоем. Дольше — слой твёрже и крепче держится, но мелкие детали «заплывают». "
       "Нижние слои светят дольше, чтобы модель прилипла к платформе."},
      {"pwm", Scene::Cycle, bit(Cure), Bright, "Яркость (ШИМ)",
       "Яркость экрана во время засветки, 255 — полная. Чем тусклее свет, тем больше времени нужно слою."},
      {"waitAfterCure", Scene::Cycle, bit(WaitCure), NoExtra, "Пауза после засветки",
       "Платформа стоит на месте после засветки: слой успевает затвердеть, прежде чем его оторвут от плёнки."},
      {"waitAfterLift", Scene::Cycle, bit(WaitLift), NoExtra, "Пауза после подъёма",
       "Платформа ждёт наверху: смола успевает стечь и выровняться под моделью."},
      {"waitBeforeCure", Scene::Cycle, bit(WaitBefore), NoExtra, "Пауза до засветки",
       "Платформа уже опущена и ждёт: смола под слоем успокаивается, пузырьки уходят."},
      {"lightOffDelay", Scene::Cycle, bit(WaitBefore), NoExtra, "Задержка выключения света",
       "Одна пауза между слоями вместо трёх: от конца движения до следующей засветки."},
      {"waitMode", Scene::Cycle, bit(WaitCure) | bit(WaitLift) | bit(WaitBefore), NoExtra, "Режим ожидания",
       "Какие паузы пишутся в файл: три паузы цикла (после засветки, после подъёма, до засветки) или одна задержка "
       "выключения света."},
      {"liftHeight", Scene::Cycle, bit(Lift1), Height, "Высота подъёма 1",
       "Первый, медленный участок подъёма: на нём слой отрывается от плёнки."},
      {"liftSpeed", Scene::Cycle, bit(Lift1), Speed, "Скорость подъёма 1",
       "Скорость отрыва слоя от плёнки. Медленнее — меньше нагрузка на модель и поддержки."},
      {"liftHeight2", Scene::Cycle, bit(Lift2), Height, "Высота подъёма 2",
       "Второй, быстрый участок подъёма, когда слой уже оторван."},
      {"liftSpeed2", Scene::Cycle, bit(Lift2), Speed, "Скорость подъёма 2",
       "Скорость второго участка подъёма: слой уже свободен, можно быстрее."},
      {"retractSpeed", Scene::Cycle, bit(Ret1), Speed, "Скорость опускания 1",
       "Платформа быстро идёт вниз, пока она далеко от плёнки."},
      {"retractSpeed2", Scene::Cycle, bit(Ret2), Speed, "Скорость опускания 2",
       "Последний участок у плёнки — медленно, чтобы выдавить смолу и не давить на слой."},
      {"layerH", Scene::Layers, 0, NoExtra, "Толщина слоя",
       "Толщина одного слоя. Тоньше — глаже поверхность, но печать дольше."},
      {"bottomLayers", Scene::Layers, 1, NoExtra, "Нижние слои",
       "Сколько первых слоёв светится дольше, чтобы модель прочно прилипла к платформе."},
      {"transition", Scene::Layers, 2, NoExtra, "Переходные слои",
       "Слои между нижними и обычными: время засветки уменьшается плавно, без резкой ступеньки."},
      {"transitionExclusive", Scene::Layers, 2, NoExtra, "Переход до k/(N+1)",
       "Шаг перехода считается как k/(N+1): последний переходный слой ещё не доходит до обычного времени."},
      {"aa", Scene::Gray, 0, NoExtra, "Сглаживание",
       "Пиксели на краю слоя светятся не полностью, а частично: край выходит гладким, без «лесенки»."},
      {"grayLevel", Scene::Gray, 0, NoExtra, "Gray Scale Level",
       "Сколько уровней серого берётся для краёв слоя. Больше уровней — плавнее край."},
      // the support sizes
      {"penetration", Scene::Support, 0, NoExtra, "Вдавливание в модель",
       "На сколько кончик входит в модель. Глубже — крепче держит, но след заметнее."},
      {"contactD", Scene::Support, 0, NoExtra, "Диаметр контакта",
       "Толщина кончика там, где он касается модели. Тоньше — меньше след, но держит слабее."},
      {"tipLength", Scene::Support, 0, NoExtra, "Длина кончика", "Длина тонкой части от модели до колонны."},
      {"breakD", Scene::Support, 0, NoExtra, "Шарик слома",
       "Утолщение у кончика: здесь поддержка ломается при снятии, и след остаётся маленьким."},
      {"columnD", Scene::Support, 0, NoExtra, "Диаметр колонны", "Толщина основного ствола поддержки."},
      {"baseD", Scene::Support, 0, NoExtra, "Диаметр основания",
       "Ширина «пятки» поддержки на платформе. Шире — крепче стоит."},
      {"baseH", Scene::Support, 0, NoExtra, "Высота основания", "Толщина «пятки» на платформе."},
      {"coneH", Scene::Support, 0, NoExtra, "Высота конуса", "Высота перехода от колонны к основанию."},
      {"coneStart", Scene::Support, 0, NoExtra, "Низ конуса (доля)", "Ширина низа конуса в долях диаметра основания."},
      {"baseTipContactD", Scene::Support, 0, NoExtra, "Нижний контакт",
       "У поддержки, которая стоит на модели: толщина нижнего кончика."},
      {"baseTipLength", Scene::Support, 0, NoExtra, "Нижний кончик",
       "У поддержки, которая стоит на модели: длина нижнего кончика."},
      // the auto-support presets
      {"island0Spacing", Scene::Spacing, 0, NoExtra, "Шаг на мелких островах", kIslandStep},
      {"island1Spacing", Scene::Spacing, 0, NoExtra, "Шаг на средних островах", kIslandStep},
      {"island2Spacing", Scene::Spacing, 0, NoExtra, "Шаг на крупных островах", kIslandStep},
      {"overhang0Spacing", Scene::Spacing, 0, NoExtra, "Шаг на мелких нависаниях", kOverhangStep},
      {"overhang1Spacing", Scene::Spacing, 0, NoExtra, "Шаг на средних нависаниях", kOverhangStep},
      {"overhang2Spacing", Scene::Spacing, 0, NoExtra, "Шаг на крупных нависаниях", kOverhangStep},
      {"island1From", Scene::None, 0, NoExtra, "Средние острова от", "Острова больше этой площади получают шаг средних."},
      {"island2From", Scene::None, 0, NoExtra, "Крупные острова от", "Острова больше этой площади получают шаг крупных."},
      {"overhang1From", Scene::None, 0, NoExtra, "Средние нависания от",
       "Нависания, под которыми больше этого объёма, получают шаг средних."},
      {"overhang2From", Scene::None, 0, NoExtra, "Крупные нависания от",
       "Нависания, под которыми больше этого объёма, получают шаг крупных."},
      {"ignoreOverhangUnder", Scene::Angle, 0, NoExtra, "Самонесущий угол",
       "Поверхности, отклонённые от вертикали меньше этого угла, печатаются сами, без поддержек."},
      {"overhangMinArea", Scene::None, 0, NoExtra, "Мин. площадь нависания",
       "Нависания меньше этой площади не поддерживаются."},
      {"stabilizationDensity", Scene::Spacing, 0, NoExtra, "Плотность стабилизации",
       "Сколько дополнительных поддержек встаёт на крутых стенках, чтобы деталь не качалась."},
      {"stabilizationMinArea", Scene::None, 0, NoExtra, "Мин. площадь стабилизации",
       "Участки меньше этой площади не стабилизируются."},
      {"stabilizationAngle", Scene::Angle, 0, NoExtra, "Угол стабилизации",
       "Стенки круче этого угла получают стабилизирующие поддержки."},
      {"searchGround", Scene::None, 0, NoExtra, "Длина наклона",
       "На сколько колонна может уйти вбок, чтобы дойти до платформы, а не встать на модель."},
      {"islands", Scene::None, 0, NoExtra, "Острова",
       "Участки слоя, под которыми ничего нет: они висят в воздухе и без поддержки отпадут."},
      {"overhangs", Scene::Angle, 0, NoExtra, "Нависания",
       "Поверхности, обращённые вниз, слишком пологие, чтобы держаться сами."},
      {"stabilization", Scene::None, 0, NoExtra, "Стабилизация",
       "Редкие поддержки на крутых стенках, чтобы деталь не отрывалась и не качалась."},
      {"onlyOnGround", Scene::None, 0, NoExtra, "Только от платформы",
       "Поддержки не ставятся на саму модель: точки, откуда до платформы не дойти, пропускаются."},
      {"lift", Scene::None, 0, NoExtra, "Поднять на", "Модель поднимается над платформой, чтобы под ней поместились поддержки."},
      // braces, raft, a row by hand
      {"rowStep", Scene::Spacing, 0, NoExtra, "Шаг ряда",
       "Alt и два клика по модели: между точками встанет ряд поддержек с этим шагом."},
      {"braceStep", Scene::Braces, 0, NoExtra, "Шаг распорок",
       "Расстояние по высоте между уровнями распорок между колоннами."},
      {"braceCross", Scene::Braces, 1, NoExtra, "Крест", "Диагонали между уровнями вместо горизонтальной перекладины."},
      {"raftThickness", Scene::Raft, 0, NoExtra, "Толщина подложки", "Толщина общей пластины под основаниями поддержек."},
      {"raftMargin", Scene::Raft, 1, NoExtra, "Запас подложки",
       "На сколько подложка выступает за основания поддержек и за контур модели."},
  };
  return h;
}

const Hint* find(const std::string& key) {
  for (const Hint& h : hints())
    if (key == h.key) return &h;
  return nullptr;
}

double wave(double t) { return 0.5 - 0.5 * std::cos(2 * kPi * t); }  // 0 → 1 → 0 over the loop

void bar(QPainter& p, QPointF a, QPointF b) {  // a measure: a line with ticks across its ends
  const QPointF d = b - a;
  const double len = std::hypot(d.x(), d.y());
  if (len < 1e-6) return;
  const QPointF n(-d.y() / len * 4, d.x() / len * 4);
  p.drawLine(a, b);
  p.drawLine(a - n, a + n);
  p.drawLine(b - n, b + n);
}

// ---- the layer cycle: the platform with the model over the film, the light under it, a time line below
void paintCycle(QPainter& p, const Hint& h, double t) {
  static const double dur[kPhases] = {0.16, 0.08, 0.14, 0.10, 0.08, 0.10, 0.14, 0.10};
  double total = 0;
  for (double d : dur) total += d;
  int phase = kPhases - 1;
  double local = 1, acc = 0;
  for (int i = 0; i < kPhases; ++i) {
    const double d = dur[i] / total;
    if (t < acc + d) {
      phase = i;
      local = std::clamp((t - acc) / d, 0.0, 1.0);
      break;
    }
    acc += d;
  }
  constexpr double a = 0.45, b = 0.55, travel = 56;  // the two lift stages, as parts of the travel in px
  double z = 0;
  switch (phase) {
    case Lift1: z = a * local; break;
    case Lift2: z = a + b * local; break;
    case WaitLift: z = a + b; break;
    case Ret1: z = (a + b) - b * local; break;
    case Ret2: z = a * (1 - local); break;
    default: z = 0;
  }
  const double filmY = kH - 34, modelH = 26, plateW = 120, x0 = (kW - plateW) / 2;
  // the vat: resin over the film, the screen under it
  p.setPen(Qt::NoPen);
  p.setBrush(kResin);
  p.drawRect(QRectF(30, filmY - 36, kW - 60, 36));
  p.setPen(QPen(dimC(), 1.5));
  p.drawLine(QPointF(30, filmY - 40), QPointF(30, filmY));
  p.drawLine(QPointF(kW - 30, filmY - 40), QPointF(kW - 30, filmY));
  p.setPen(QPen(partC(), 1));
  p.drawLine(QPointF(30, filmY), QPointF(kW - 30, filmY));  // the film
  p.setPen(Qt::NoPen);
  p.setBrush(theme::neutral(QColor(0x2a, 0x2d, 0x33)));
  p.drawRect(QRectF(30, filmY + 2, kW - 60, 6));  // the screen
  if (phase == Cure) {
    double glow = std::sin(kPi * local);
    if (h.extra == Bright) glow *= 0.25 + 0.75 * wave(t * 4);
    QColor c = kLight;
    c.setAlphaF(0.25 + 0.75 * glow);
    p.setBrush(c);
    p.drawRect(QRectF(x0 + 25, filmY + 2, plateW - 50, 6));
    c.setAlphaF(0.22 * glow);
    p.setBrush(c);
    p.drawRect(QRectF(x0 + 25, filmY - 30, plateW - 50, 30));
  }
  // the platform and the model hanging from it
  const double modelBottom = filmY - z * travel;
  const double plateY = modelBottom - modelH - 6;
  p.setBrush(plateC());
  p.drawRect(QRectF(x0, plateY, plateW, 6));
  p.drawRect(QRectF(kW / 2.0 - 4, 0, 8, plateY));
  p.setBrush(modelC());
  p.drawRect(QRectF(x0 + 25, plateY + 6, plateW - 50, modelH));
  p.setPen(QPen(theme::neutral(QColor(0x58, 0x5e, 0x66)), 1));
  for (double y = plateY + 11; y < modelBottom; y += 5) p.drawLine(QPointF(x0 + 25, y), QPointF(x0 + plateW - 25, y));
  // what the parameter changes: the travel of its stage, the way the platform goes, a clock while it waits
  p.setPen(QPen(accentC(), 1.5));
  if (h.extra == Height) {
    const bool first = h.focus & bit(Lift1);
    const double from = first ? 0 : a, to = first ? a : a + b, xd = x0 + plateW + 18;
    bar(p, QPointF(xd, filmY - from * travel), QPointF(xd, filmY - to * travel));
  }
  const bool focusNow = h.focus & (1 << phase);
  if (h.extra == Speed && focusNow) {
    const bool up = phase == Lift1 || phase == Lift2;
    const double xa = x0 - 16, ym = plateY + modelH / 2, tip = up ? ym - 12 : ym + 12, back = up ? 5 : -5;
    p.setPen(QPen(accentC(), 2));
    p.drawLine(QPointF(xa, ym + (up ? 12 : -12)), QPointF(xa, tip));
    p.drawLine(QPointF(xa, tip), QPointF(xa - 4, tip + back));
    p.drawLine(QPointF(xa, tip), QPointF(xa + 4, tip + back));
  }
  if ((phase == WaitCure || phase == WaitLift || phase == WaitBefore) && focusNow) {
    const QPointF c(kW - 22, 20);
    p.setPen(QPen(accentC(), 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(c, 9, 9);
    const double ang = 2 * kPi * local - kPi / 2;
    p.drawLine(c, c + QPointF(7 * std::cos(ang), 7 * std::sin(ang)));
  }
  // the time line of one layer, the parameter's part lit
  const double bx = 12, bw = kW - 24, by = kH - 14;
  acc = 0;
  p.setPen(Qt::NoPen);
  for (int i = 0; i < kPhases; ++i) {
    const double d = dur[i] / total;
    p.setBrush((h.focus & (1 << i)) ? accentC() : dimC());
    p.drawRect(QRectF(bx + acc * bw + 1, by, d * bw - 2, 6));
    acc += d;
  }
  p.setBrush(theme::neutral(Qt::white));
  p.drawRect(QRectF(bx + t * bw - 1, by - 3, 2, 12));
}

// ---- the layers: they grow one by one under the platform, the bottom ones wider, the transition ones between
void paintLayers(QPainter& p, const Hint& h, double t) {
  constexpr int kLayers = 14, kBottomN = 3, kTransitionN = 4;
  constexpr double lh = 6;
  const double filmY = kH - 20;
  const int n = std::min(kLayers, 1 + static_cast<int>(t * (kLayers + 3)));
  p.setPen(QPen(partC(), 1));
  p.drawLine(QPointF(30, filmY), QPointF(kW - 30, filmY));
  const double plateY = filmY - n * lh - 6;
  p.setPen(Qt::NoPen);
  p.setBrush(plateC());
  p.drawRect(QRectF(70, plateY, kW - 140, 6));
  p.drawRect(QRectF(kW / 2.0 - 4, 0, 8, plateY));
  const QColor normal = theme::neutral(QColor(0xb0, 0xb6, 0xbe));
  for (int i = 0; i < n; ++i) {  // i = 0 is the first layer, on the platform
    QColor c = normal;
    double grow = 0;
    if (i < kBottomN) {
      c = kBottom;
      grow = 6;
    } else if (i < kBottomN + kTransitionN) {
      const double k = double(i - kBottomN + 1) / (kTransitionN + 1);
      c = QColor::fromRgbF(kBottom.redF() + (normal.redF() - kBottom.redF()) * k,
                           kBottom.greenF() + (normal.greenF() - kBottom.greenF()) * k,
                           kBottom.blueF() + (normal.blueF() - kBottom.blueF()) * k);
      grow = 6 * (1 - k);
    }
    const bool lit = (h.focus == 1 && i < kBottomN) || (h.focus == 2 && i >= kBottomN && i < kBottomN + kTransitionN) ||
                     (h.focus == 0 && i == n - 1);
    if (!lit && h.focus != 0) c = c.darker(170);
    p.setBrush(c);
    p.setPen(lit ? QPen(accentC(), 1.5) : QPen(bgC(), 1));
    p.drawRect(QRectF(95 - grow, plateY + 6 + i * lh, kW - 190 + 2 * grow, lh));
  }
  if (h.focus == 0) {  // the thickness of a layer, measured
    const double y = plateY + 6 + (n - 1) * lh, x = kW - 78;
    p.setPen(QPen(accentC(), 1.5));
    p.drawLine(QPointF(x, y), QPointF(x + 14, y));
    p.drawLine(QPointF(x, y + lh), QPointF(x + 14, y + lh));
    p.drawLine(QPointF(x + 10, y - 8), QPointF(x + 10, y + lh + 8));
  }
}

// ---- anti-aliasing: an edge across pixels, hard and then in grays
void paintGray(QPainter& p, double t) {
  constexpr int cols = 16, rows = 8;
  constexpr double cell = 14, y0 = 7.2, slope = 0.38;  // the edge, in pixels
  const double ox = (kW - cols * cell) / 2, oy = 8;
  const bool smooth = t >= 0.5;
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c) {
      int hit = 0;
      for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx) hit += (r + (sy + 0.5) / 4) > y0 - slope * (c + (sx + 0.5) / 4);
      double cover = hit / 16.0;
      if (!smooth) cover = cover >= 0.5 ? 1 : 0;
      const int g = static_cast<int>(0x22 + cover * (0xe8 - 0x22));
      p.fillRect(QRectF(ox + c * cell, oy + r * cell, cell - 1, cell - 1), QColor(g, g, g));
    }
  p.setPen(QPen(accentC(), 1.5));
  p.drawLine(QPointF(ox, oy + y0 * cell), QPointF(ox + cols * cell, oy + (y0 - slope * cols) * cell));
  p.setPen(textC());
  p.drawText(QRectF(0, kH - 24, kW, 20), Qt::AlignCenter,
             smooth ? lang::tr("со сглаживанием") : lang::tr("без сглаживания"));
}

// ---- spacing: a surface held by a row of supports, their step breathing
void paintSpacing(QPainter& p, double t) {
  const double s = 16 + 22 * wave(t), top = 34, bottom = kH - 16;
  p.setPen(Qt::NoPen);
  p.setBrush(modelC());
  p.drawRect(QRectF(20, 14, kW - 40, top - 14));
  p.setBrush(plateC());
  p.drawRect(QRectF(10, bottom, kW - 20, 4));
  std::vector<double> xs;
  for (double x = 30; x <= kW - 30; x += s) xs.push_back(x);
  p.setBrush(partC());
  for (double x : xs) {
    QPainterPath path;
    path.moveTo(x - 0.8, top);
    path.lineTo(x + 0.8, top);
    path.lineTo(x + 2, top + 10);
    path.lineTo(x + 2, bottom - 4);
    path.lineTo(x + 5, bottom);
    path.lineTo(x - 5, bottom);
    path.lineTo(x - 2, bottom - 4);
    path.lineTo(x - 2, top + 10);
    path.closeSubpath();
    p.drawPath(path);
  }
  if (xs.size() >= 2) {
    p.setPen(QPen(accentC(), 1.5));
    const double y = (top + bottom) / 2;
    bar(p, QPointF(xs[0] + 3, y), QPointF(xs[1] - 3, y));
  }
}

// ---- angle: a surface turning from a wall to a ceiling; past the angle it needs supports
void paintAngle(QPainter& p, double t) {
  constexpr double kLimit = 45;         // the angle drawn, from the vertical
  const double deg = 5 + 80 * wave(t);  // the surface's angle from the vertical
  const QPointF pivot(kW / 2.0 - 30, 24);
  const double len = 104, rad = deg * kPi / 180, lr = kLimit * kPi / 180;
  const QPointF end = pivot + QPointF(len * std::sin(rad), len * std::cos(rad));
  const bool needs = deg > kLimit;
  p.setPen(QPen(dimC(), 1, Qt::DashLine));
  p.drawLine(pivot, pivot + QPointF(len * std::sin(lr), len * std::cos(lr)));
  p.drawLine(pivot, pivot + QPointF(0, len));
  QPainterPath part;  // the model above the surface
  part.moveTo(pivot);
  part.lineTo(end);
  part.lineTo(QPointF(end.x(), pivot.y() - 12));
  part.lineTo(QPointF(pivot.x(), pivot.y() - 12));
  part.closeSubpath();
  p.setPen(Qt::NoPen);
  p.setBrush(modelC());
  p.drawPath(part);
  p.setPen(QPen(needs ? QColor(0xff, 0x6b, 0x5b) : QColor(0x4c, 0xc3, 0x7a), 3));
  p.drawLine(pivot, end);
  if (needs) {  // supports under it, down to the platform
    p.setPen(QPen(accentC(), 1.5));
    for (double k = 0.3; k <= 1.0; k += 0.35) {
      const QPointF a = pivot + (end - pivot) * k;
      p.drawLine(a, QPointF(a.x(), kH - 22));
    }
  }
  p.setPen(textC());
  p.drawText(QRectF(0, kH - 20, kW, 18), Qt::AlignCenter, needs ? lang::tr("нужны поддержки") : lang::tr("держится сама"));
}

// ---- braces between two columns: their step, or crossed
void paintBraces(QPainter& p, const Hint& h, double t) {
  const double xl = 90, xr = kW - 90, top = 14, bottom = kH - 14;
  const double step = h.focus == 0 ? 16 + 18 * wave(t) : 26;
  const bool cross = h.focus == 1 && t >= 0.5;
  p.setPen(Qt::NoPen);
  p.setBrush(partC());
  p.drawRect(QRectF(xl - 3, top, 6, bottom - top));
  p.drawRect(QRectF(xr - 3, top, 6, bottom - top));
  p.setPen(QPen(accentC(), 2));
  double prev = -1;
  for (double y = bottom - 10; y > top + 6; y -= step) {
    if (!cross) p.drawLine(QPointF(xl, y), QPointF(xr, y));
    else if (prev >= 0) {
      p.drawLine(QPointF(xl, prev), QPointF(xr, y));
      p.drawLine(QPointF(xr, prev), QPointF(xl, y));
    }
    prev = y;
  }
  if (h.focus == 0) {
    p.setPen(QPen(textC(), 1.5));
    bar(p, QPointF(xr + 16, bottom - 10), QPointF(xr + 16, bottom - 10 - step));
  }
}

// ---- the raft under the supports: its thickness and how far it reaches past them
void paintRaft(QPainter& p, const Hint& h, double t) {
  const double th = h.focus == 0 ? 4 + 10 * wave(t) : 6, margin = h.focus == 1 ? 4 + 26 * wave(t) : 14;
  const double bottom = kH - 16, top = 20, xs[] = {80, kW / 2.0, kW - 80};
  p.setPen(Qt::NoPen);
  p.setBrush(plateC());
  p.drawRect(QRectF(10, bottom, kW - 20, 4));  // the platform
  p.setBrush(modelC());
  p.drawRect(QRectF(60, top - 8, kW - 120, 8));  // the model
  const double raftTop = bottom - th;
  p.setBrush(accentC().darker(140));
  p.drawRect(QRectF(xs[0] - 9 - margin, raftTop, xs[2] - xs[0] + 18 + 2 * margin, th));
  p.setBrush(partC());
  for (double x : xs) {
    p.drawRect(QRectF(x - 2, top, 4, raftTop - top - 4));
    p.drawRect(QRectF(x - 9, raftTop - 4, 18, 4));
  }
  p.setPen(QPen(accentC(), 1.5));
  if (h.focus == 0) bar(p, QPointF(kW - 16, raftTop), QPointF(kW - 16, bottom));
  else bar(p, QPointF(xs[2] + 9, raftTop - 10), QPointF(xs[2] + 9 + margin, raftTop - 10));
}

class Canvas : public QWidget {
 public:
  Canvas() { setFixedSize(kW, kH); }
  const Hint* hint = nullptr;
  double t = 0;

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), bgC());
    if (!hint) return;
    switch (hint->scene) {
      case Scene::Cycle: paintCycle(p, *hint, t); break;
      case Scene::Layers: paintLayers(p, *hint, t); break;
      case Scene::Gray: paintGray(p, t); break;
      case Scene::Spacing: paintSpacing(p, t); break;
      case Scene::Angle: paintAngle(p, t); break;
      case Scene::Braces: paintBraces(p, *hint, t); break;
      case Scene::Raft: paintRaft(p, *hint, t); break;
      default: break;
    }
  }
};

class Popup : public QWidget {
 public:
  Popup() : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint) {
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_StyledBackground);
    setObjectName("paramHint");
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(12, 10, 12, 12);
    v->setSpacing(8);
    title_ = new QLabel;
    title_->setObjectName("paramHintTitle");
    canvas_ = new Canvas;
    diagram_ = new SupportDiagram;
    diagram_->setFixedSize(kW, kH);
    text_ = new QLabel;
    text_->setObjectName("paramHintText");
    text_->setWordWrap(true);
    text_->setFixedWidth(kW);
    v->addWidget(title_);
    v->addWidget(canvas_);
    v->addWidget(diagram_);
    v->addWidget(text_);
    frame_.setInterval(kFrameMs);
    connect(&frame_, &QTimer::timeout, this, [this] { setTime(std::fmod(t_ + double(kFrameMs) / kLoopMs, 1.0)); });
    hide_.setSingleShot(true);
    hide_.setInterval(kHideDelayMs);
    connect(&hide_, &QTimer::timeout, this, [this] {
      frame_.stop();
      hide();
    });
  }

  void set(const Hint& h, const Values& values, double t) {
    hint_ = &h;
    values_ = values;
    title_->setText(lang::tr(h.title));
    text_->setText(lang::tr(h.text));
    canvas_->hint = &h;
    canvas_->setVisible(h.scene != Scene::None && h.scene != Scene::Support);
    diagram_->setVisible(h.scene == Scene::Support);
    if (h.scene == Scene::Support) {
      for (const auto& [k, v] : values) diagram_->setValue(k, v);
      diagram_->setFocusKey(h.key);
    }
    setTime(t);
    adjustSize();
  }

  void showAt(QWidget* anchor) {
    hide_.stop();
    const QRect a(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    const QScreen* screen = anchor->screen();
    const QRect s = screen ? screen->availableGeometry() : QRect(0, 0, 4000, 4000);
    // beside the field, on the side with room (the side panel is at the right of the window)
    int x = a.left() - width() - 10;
    if (x < s.left()) x = a.right() + 10;
    x = std::clamp(x, s.left(), std::max(s.left(), s.right() - width()));
    const int y = std::clamp(a.top() - 20, s.top(), std::max(s.top(), s.bottom() - height()));
    move(x, y);
    show();
    raise();
    frame_.start();
  }

  void leave() { hide_.start(); }
  void cancelLeave() { hide_.stop(); }

 private:
  void setTime(double t) {
    t_ = t;
    canvas_->t = t;
    canvas_->update();
    if (hint_ && hint_->scene == Scene::Support) {  // the parameter's number grows and shrinks around its value
      const auto it = values_.find(hint_->key);
      double v = (it != values_.end() ? it->second : 1.0) * (0.6 + 0.8 * wave(t));
      if (std::string(hint_->key) == "coneStart") v = std::clamp(v, 0.05, 1.0);
      diagram_->setValue(hint_->key, v);
    }
  }

  QLabel *title_, *text_;
  Canvas* canvas_;
  SupportDiagram* diagram_;
  QTimer frame_, hide_;
  const Hint* hint_ = nullptr;
  Values values_;
  double t_ = 0;
};

Popup& popup() {
  static QPointer<Popup> p;
  if (!p) p = new Popup;
  return *p;
}

class Watch : public QObject {
 public:
  Watch(QObject* parent, const Hint& h, std::function<Values()> values)
      : QObject(parent), hint_(h), values_(std::move(values)) {
    delay_.setSingleShot(true);
    delay_.setInterval(kShowDelayMs);
    connect(&delay_, &QTimer::timeout, this, [this] {
      if (!anchor_ || !anchor_->isVisible()) return;
      popup().set(hint_, values_ ? values_() : Values{}, 0);
      popup().showAt(anchor_);
    });
  }
  bool eventFilter(QObject* o, QEvent* e) override {
    switch (e->type()) {
      case QEvent::Enter:
        anchor_ = qobject_cast<QWidget*>(o);
        popup().cancelLeave();
        delay_.start();
        break;
      case QEvent::Leave:
      case QEvent::Hide:
      case QEvent::MouseButtonPress:
      case QEvent::Wheel:
        delay_.stop();
        popup().leave();
        break;
      default: break;
    }
    return false;
  }

 private:
  const Hint& hint_;
  std::function<Values()> values_;
  QPointer<QWidget> anchor_;
  QTimer delay_;
};

}  // namespace

void attach(const std::string& key, std::initializer_list<QWidget*> widgets, std::function<Values()> values) {
  const Hint* h = find(key);
  if (!h || widgets.size() == 0 || !*widgets.begin()) return;
  auto* watch = new Watch(*widgets.begin(), *h, std::move(values));
  for (QWidget* w : widgets)
    if (w) w->installEventFilter(watch);
}

bool known(const std::string& key) { return find(key) != nullptr; }

QImage render(const std::string& key, double t, const Values& values) {
  const Hint* h = find(key);
  if (!h) return {};
  Popup p;
  p.set(*h, values, t);
  return p.grab().toImage();
}

}  // namespace paramhint
