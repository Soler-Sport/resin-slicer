// Automatic supports, after the scheme of Lychee Slicer described in docs/HANDBOOK_supports_lychee.md:
// support points of three kinds (islands, overhangs, stabilization), then supports made from them in three passes
// (straight pillars, a tilted search for the floor, a base on the model), then their geometry.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "rs/mesh.h"
#include "rs/primitives.h"

namespace rs {

// The dimensions of one support size (handbook 4.2), mm.
struct SupportSize {
  std::string id, name;
  double contactD = 0.3;  // tip diameter where it touches the model
  double tipD = 1.2;      // tip diameter at the joint with the column
  double tipLength = 2;
  double columnD = 1.2;   // column ("mid") diameter
  double baseD = 5.5, baseH = 0.275;
  double coneH = 1.5;       // height of the cone between the base disc and the column
  double coneStart = 0.3;   // its lower radius, as a share of baseD
  double breakD = 0.6;      // the break point: a ball on the tip this wide (0 or not wider than the contact: none)
  double penetration = 0.05;  // how far the tips go into the model, mm (so that the contact fuses with it)
  double baseTipContactD = 0.3, baseTipD = 1.1, baseTipLength = 2;  // the lower tip of a support standing on the model
};

// A size class: from `from` (island area mm², overhang supported volume mm³) points are `spacing` mm apart and
// get the size `size`.
struct SupportClass {
  double from = 0, spacing = 2;
  std::string size;
};

// A reinforcement class (Lychee: secondary): a region whose material straight above it, counted up to `height` mm,
// reaches `from` mm³ gets points `spacing` mm apart of the size `size`.
struct SecondaryClass {
  double from = 0, spacing = 1.8, height = 1.5;
  std::string size;
};

// Braces between the columns of neighbouring supports on the plate (the plain pillars and the vertical part of the
// leaning ones): bars at heights `stepZ` apart, horizontal or crossed. Pairs of near columns are joined (each support
// with its `neighbours` nearest within `maxDistance` mm), a bar that would run through the model or through another
// column is left out. Returns supports of kind Reinforcement with `brace` set, tip and base being the ends.
struct BraceOptions {
  double stepZ = 6;         // height between levels of bars, mm
  double maxDistance = 14;  // longest bar (distance of the two columns), mm
  int neighbours = 3;       // how many nearest columns each one is joined to
  bool cross = true;        // diagonals between levels (an X) instead of a bar at every level
  bool ends = true;         // crossed: a bar at the lowest and the highest level too
  int levels = 0;           // at most this many gaps between levels, from the lowest one (0: up the whole column)
  // crossed: this much bare column between one X and the next, mm; the last X then ends at the top (0: one on another)
  double gapZ = 0;
  double diameter = 0.8;    // thickness of the bars, mm
  // When not empty: only these supports (indices into the list given) are joined, among themselves; the others
  // still stand in the way of a bar.
  std::vector<size_t> only;
};
// An auto-support preset (handbook 4.1).
struct AutoSupportPreset {
  std::string id, name;
  bool islands = true;
  std::array<SupportClass, 3> islandClasses;
  bool overhangs = true;
  double ignoreOverhangUnder = 40;  // degrees from the vertical: steeper surfaces carry themselves
  double overhangMinArea = 1.7;     // mm²
  std::array<SupportClass, 3> overhangClasses;  // `from` is the supported volume
  // Reinforcement (Lychee: secondary): faces looking down at most (90 - secondaryAngle) degrees from straight down;
  // with the overhangs on, only those steeper than the overhangs take. A region of them gets the largest class its
  // material reaches (see SecondaryClass). On in Default (as in Lychee), off in Interior and the learned presets.
  bool secondary = false;
  double secondaryAngle = 20;
  std::array<SecondaryClass, 3> secondaryClasses{SecondaryClass{0.1, 1.8, 1.5, "spl0"}, SecondaryClass{7, 1.8, 2.4, "spl1"},
                                                 SecondaryClass{12, 1.8, 3.2, "spl2"}};
  bool stabilization = true;
  double stabilizationDensity = 7.9, stabilizationMinArea = 3.4, stabilizationAngle = 10;
  std::string stabilizationSize;
  double searchGround = 20;  // longest tilted column part when a straight one can't reach the floor, mm
  bool onlyOnGround = false;
  bool autolift = true;
  double liftHeight = 5;
  // "wheels", "other" or "oleg" (Олежка, for any model, sizes too): the points come from the placement learned on projects people supported (the islands as
  // above, the rest by learnedSupportPoints; the overhang settings are not used, stabilization only fills the faces
  // looking down that the learned points left bare)
  std::string learned;
  double learnedThreshold = 0.5, learnedSpacing = 0.8;  // picked on projects kept out of the training
  // Supports tied together as people do in Lychee ("links"; fitted with rs_cli lyslinks): joinNearSupports with
  // `joinTips` mm and `joinAngle` degrees (0 mm: none), then, with `braces`, makeBraces with `brace`.
  double joinTips = 0, joinAngle = 27;
  bool braces = false;
  BraceOptions brace;
};

struct SupportCatalog {
  std::vector<SupportSize> sizes;
  std::vector<AutoSupportPreset> presets;
  const SupportSize* size(const std::string& id) const;
  const AutoSupportPreset* preset(const std::string& id) const;
};

// The two presets and five sizes of Lychee 8 (the same values as data/supports/supports.json).
SupportCatalog defaultSupportCatalog();
// Reads a supports file ({"sizes": [...], "presets": [...]}); entries with the id of a built-in one replace it,
// others are added.
bool loadSupportCatalog(const std::string& path, SupportCatalog& out, std::string& err);

enum class SupportKind { Island = 1, Reinforcement = 2, Overhang = 3, Stabilization = 4, Manual = 5 };
inline constexpr int kSupportKinds = 6;  // indexable by SupportKind

struct SupportPoint {
  Vec3 p;  // on the model surface, world coordinates
  Vec3 n;  // outward surface normal
  SupportKind kind = SupportKind::Overhang;
  SupportSize size;
};

// One finished support: tip on the model, an optional bend, and a base on the plate or on the model.
struct Support {
  SupportKind kind = SupportKind::Overhang;
  SupportSize size;
  Vec3 tip;      // contact point on the model
  Vec3 tipJoin;  // end of the tip cone
  Vec3 knee;     // where a tilted column turns straight down (== tipJoin for a straight pillar)
  Vec3 base;     // on the plate (z = 0) or the contact point of the lower tip on the model
  bool onModel = false;
  // The direction the lower tip of a support on the model leaves the surface in (straight up for the supports made
  // here; a support taken from another program's project may stand on a slanted face).
  Vec3 footDir{0, 0, 1};
  // A bar between two supports, from `tip` to `base`, without tips or a base of its own.
  bool brace = false;
  // Ends on the column of another support, at `base` on its axis: a slanted part from the end of the tip, no foot of
  // its own (`footDir` is then the way that column runs up there).
  bool joined = false;
};

struct SupportReport {
  std::array<int, kSupportKinds> points{}, made{}, cancelled{};
  int pillars = 0, tilted = 0, onModel = 0;
  int total() const { return pillars + tilted + onModel; }
};

struct SupportControl {
  std::atomic<bool> cancel{false};
  std::function<void(int done, int total)> progress;  // layers of the island search, from worker threads
  int threads = 0;                                    // 0 = hardware concurrency
};

// Finds the support points of a model in world coordinates (z = 0 is the plate). `layerHeight` is the step of the
// island search. Points closer than 0.3 mm to the plate are dropped: the plate carries them.
std::vector<SupportPoint> findSupportPoints(const Mesh& model, const AutoSupportPreset& preset,
                                            const SupportCatalog& cat, double layerHeight,
                                            SupportControl* ctl = nullptr);

// Learned placement: points spread over the faces that look down at most kCandidateMaxAngle from straight down, each
// with what a model trained on projects people supported in Lychee looks at (tools/lychee_fit.py). The order of the
// features is that of the training: change it only together with a new training.
inline constexpr int kCandidateFeatures = 24;
inline constexpr double kCandidateMaxAngle = 65;  // people put next to no tip on steeper faces
struct SupportCandidate {
  Vec3 p, n;
  std::array<float, kCandidateFeatures> f;
};
std::vector<SupportCandidate> supportCandidates(const Mesh& model);

// Wheels and Other trained apart (wheels are most of the projects and are supported otherwise); Oleg (Олежка, tools/
// oleg_train.py) on all of them, with 24 features, and gives every point the size people would give it.
enum class LearnedSet { Wheels, Other, Oleg };
// Олежка's preset: the least likelihood of a tip and the spacing of its points, mm (also in data/supports/supports.json)
inline constexpr double kOlegThreshold = 0.4, kOlegSpacing = 0.8;
inline constexpr double kOlegBaseD = 3.5;  // the base people put, mm: the median of the 2026 projects
// How people tie supports in the 2026 projects (rs_cli lyslinks; also in data/supports/supports.json): a tip about 1 mm
// from a lower one leans onto its column, 27 degrees from the vertical (medians); a braced pair of columns (1.7 mm apart,
// 3.6 at most) gets Xs 5 mm high from near its foot up to the top of the shorter column, 2.5 mm apart (an X every 7.5
// mm, the last one ending at the top), bars 0.5 mm thick, each column with 2 neighbours.
inline constexpr double kOlegJoinTips = 1.0, kOlegJoinAngle = 27;
inline BraceOptions olegBraces() {
  BraceOptions o;
  o.stepZ = 5;
  o.maxDistance = 3.6;
  o.neighbours = 2;
  o.diameter = 0.5;
  o.ends = false;
  o.gapZ = 2.5;
  return o;
}
struct LearnedOptions {
  LearnedSet set = LearnedSet::Other;
  double threshold = 0.5;  // the least likelihood of a tip there, 0..1
  double spacing = 1.0;    // no two points closer, mm
  SupportSize size;        // of the points placed (with Oleg: what it does not predict)
};
// The size Олежка gives a support at a candidate: `base` with the contact and tip diameters, the tip length and the
// break point (none where people would give the tip none) people use there (the base, which the trees do not tell
// better than one value for all, stays).
SupportSize olegSize(const std::array<float, kCandidateFeatures>& f, SupportSize base);
// The widest break ball up to `breakD` that does not hang past an edge of the model at p (surface normal n); 0: none.
double fittingBreakD(const Mesh& model, const Vec3& p, const Vec3& n, double breakD, double contactD);
LearnedSet learnedSet(const std::string& name);  // "wheels", "oleg", else Other
// How likely people put a tip at a candidate, 0..1.
double learnedScore(LearnedSet set, const std::array<float, kCandidateFeatures>& f);
// What the trees of Олежка give a candidate: the likelihood of a tip, then the contact and tip diameters and the tip
// length, mm (unbounded, as trained), the likelihood the tip has a break point, 0..1, and its diameter, mm.
inline constexpr size_t kOlegValues = 6;
std::array<double, kOlegValues> olegValues(const std::array<float, kCandidateFeatures>& f);
// One candidate and the values the training gave it, for the tests to check the trees against.
struct OlegCheck {
  std::array<float, kCandidateFeatures> features{};
  std::array<double, kOlegValues> expected{};
};
OlegCheck olegCheck();
// The islands as findSupportPoints finds them with `preset` (nothing else holds them), then the candidates the
// learned model rates `threshold` or more, the likeliest first, none closer than `spacing` to one taken before; then,
// when the preset has stabilization, its points farther than its density from every point taken.
std::vector<SupportPoint> learnedSupportPoints(const Mesh& model, const LearnedOptions& o, const AutoSupportPreset& preset,
                                               const SupportCatalog& cat, double layerHeight,
                                               SupportControl* ctl = nullptr);

// Makes supports from the points: a straight pillar, else a tilted column within `searchGround`, else (unless
// `onlyOnGround`) a support standing on the model below. Points that fit none of them are cancelled.
std::vector<Support> buildSupports(const Mesh& model, const std::vector<SupportPoint>& points,
                                   const AutoSupportPreset& preset, SupportReport* report = nullptr);

// One support from one point (a support added by hand), by the same three passes; false when none fits.
bool buildSupport(const Mesh& model, const SupportPoint& point, const AutoSupportPreset& preset, Support& out);

// The support with its tip moved to `point` (surface normal `normal`) and its foot left where it stands: the column
// bends at a knee above the foot. Nothing is checked against the model (buildSupport does that). A brace is
// returned as it is.
Support moveSupportTip(const Support& old, const Vec3& point, const Vec3& normal);

// The point of the segment a-b nearest to p.
Vec3 nearestOnSegment(const Vec3& p, const Vec3& a, const Vec3& b);
// Whether p is on the column of `s` (its parts below the tip), within its radius and 0.2 mm.
bool onColumn(const Vec3& p, const Support& s);
// Whether the segment a-b crosses the surface of m, through the triangle grid (cells up to `cell` mm) the supports
// check their paths with. For the tests to check the grid walk against every triangle.
bool segmentCrossesMesh(const Mesh& m, const Vec3& a, const Vec3& b, double cell);

// What goes with the supports marked in `drop` (as many as `supports`): the braces with an end on the column of one of
// them and the supports joined into one, and so on (a support joined into one joined into a dropped one goes too).
void dropDependents(const std::vector<Support>& supports, std::vector<char>& drop);

// The supports of a model raised by `dz` mm (lowered when negative). The tips go with it; a column on the plate keeps
// its foot and gets longer or shorter, its knee never lower than the top of the base cone (nor than the end of its
// tip). Supports standing on the model, and joined ones, go with it whole, except a joined one ending on the straight
// part of a column on the plate. Braces whose end is left above a lowered knee are made anew between the same two
// columns, as they were made (diagonal or not, the same step and thickness); `model` is the moved one, in the
// coordinates of the supports.
std::vector<Support> liftSupports(const Mesh& model, const std::vector<Support>& supports, double dz);

// The supports of a model placed anew (turned, scaled): `move` takes a point of the old placement to where it is now.
// The tips go with the model (the tip cone keeps its length); a column on the plate goes straight down again from the
// end of its tip to the model below or the plate, as SupportBuilder::straighten does; a support standing on the model
// goes with it whole. Braces are made anew between the same two columns where those stand now, as they were made (the
// same kind, step and thickness), where they still fit; supports whose tip is left at the plate go.
// `model` is the model as it is now.
std::vector<Support> carrySupports(const Mesh& model, const std::vector<Support>& supports,
                                   const std::function<Vec3(const Vec3&)>& move);

// buildSupport again and again on the same mesh (the ghost under the cursor): the lookup grid is built once.
class SupportBuilder {
 public:
  // `modelTriangles`: how many of the first triangles are the model (the supports appended after them are in the
  // way of a new column, but straighten stands only on the model).
  explicit SupportBuilder(Mesh model, size_t modelTriangles = SIZE_MAX);
  // The same model with `obstacles` (the supports standing on it) in the way as well: the lookup grid of the model is
  // shared, only theirs is made, so a builder after each new support costs little next to a big model.
  SupportBuilder withObstacles(Mesh obstacles) const;
  bool build(const SupportPoint& point, const AutoSupportPreset& preset, Support& out) const;
  // The support made straight: the column straight down from the end of its tip to the first surface of the model
  // below it (it then stands on the model) or to the plate. The tip stays as it is; a brace is returned as it is.
  Support straighten(const Support& old) const;
  // nearestSurface of the model, through its grid: for a `maxDist` of a few mm, however big the model is.
  bool nearest(const Vec3& p, double maxDist, double maxNz, Vec3& hit, Vec3& normal) const;
  // Supports joined into one (two or more, braces left out): each keeps its tip, its slanted part runs from the end
  // of its tip to one point above the middle of them (at about 45 degrees), and one trunk goes from there to one
  // foot on the plate. False, with the reason in `why` and the supports as they were, when the trunk or a slanted
  // part would go through the model, or the tips are too far apart or too low for it.
  bool merge(std::vector<Support>& supports, std::string& why) const;

 private:
  struct Data;
  std::shared_ptr<const Data> d_;
  std::shared_ptr<const Data> obstacles_;  // its mesh and grid, all of it in the way; null when none
};

// The point of the surface of `m` nearest to `p` (within `maxDist`) among the faces whose outward normal has
// z <= maxNz (the ones a support may touch). False when there is none.
bool nearestSurface(const Mesh& m, const Vec3& p, double maxDist, double maxNz, Vec3& hit, Vec3& normal);

// The supports of a model put on a new version of it (`model`, standing where the old one stood): each tip goes to the
// nearest surface within `reach` mm that a support may touch, the foot of a support standing on the model to the
// nearest surface within `reach` as well, and the knee follows as moveSupportTip makes it. A support whose surface is
// still there stays as it was. Supports left with no surface go, and with them what depends on them (dropDependents),
// as do braces left off the column they were on. Returns how many went.
int snapSupports(const Mesh& model, std::vector<Support>& supports, double reach);

std::vector<Support> makeBraces(const Mesh& model, const std::vector<Support>& supports, const BraceOptions& o = {});

// Supports leaning onto a near column, as people join them in Lychee: a straight pillar on the plate whose tip is within
// `tipDist` mm of the tip of a lower straight pillar gets, instead of its own column, a slanted part from the end of its
// tip down to that pillar's axis, `angle` degrees from the vertical (it is then `joined`). Only where the slanted part
// stays out of the model and meets the column between its base cone and its tip; a pillar carries one such support, and
// the highest tips lean first. Returns how many were joined.
int joinNearSupports(const Mesh& model, std::vector<Support>& supports, double tipDist, double angle);

// A raft: a slab on the plate, `thickness` mm high, under all the supports that stand on the plate (their base discs
// and `margin` mm around them) and under `footprint`, the outline of the model seen from above (convex hull points,
// may be empty). Convex, resting on z = 0. The base discs of the supports lie inside it, so it fuses with them; the
// model must stand higher than `thickness`. Empty when there is nothing to stand on it.
// Other shapes follow what Lychee calls a foundation: `Discs` is the union of the base discs, each `margin` mm
// larger (it follows the bases, concave where they are apart), `Rect` the rectangle around all the base discs.
// `Concave` is one plate that follows the bases: the discs of `Discs`, joined by bands along the shortest tree through
// their centres, each band as wide as the smaller disc it joins (it never fills the empty corners `Hull` does).
enum class RaftShape { Hull = 0, Discs = 1, Rect = 2, Concave = 3 };
inline constexpr int kRaftShapeCount = 4;
struct RaftOptions {
  double thickness = 1.0;
  double margin = 3.0;
  // Discs, Rect and Concave ignore `footprint`; Discs and Concave are made of overlapping slabs
  RaftShape shape = RaftShape::Hull;
  // A 45-degree bevel round the bottom edge, mm (0: straight sides): the full outline on the plate, `chamfer` mm in at
  // the height of `chamfer`, so a scraper gets under the edge. In steps of at most 0.05 mm (a layer); not higher than
  // `thickness`.
  double chamfer = 0;
};
Mesh makeRaft(const std::vector<Support>& supports, const std::vector<Vec2>& footprint, const RaftOptions& o = {});

// The convex hull of points, counter-clockwise, without repeated points.
std::vector<Vec2> convexHull(std::vector<Vec2> points);

// Closed, outward-facing solids of the supports (overlapping parts union under the non-zero fill rule).
// `segments` is the roundness of columns and balls: the default is what is sliced and exported, kSupportViewSegments
// is for the screen.
constexpr int kSupportViewSegments = 28;
// Which parts to build (flags): the solid is tips + middles + bases; the screen may show only some of them, or dots
// on the contacts, or thin lines along the supports instead.
enum : unsigned { kPartTips = 1, kPartMiddles = 2, kPartBases = 4, kPartContacts = 8, kPartLines = 16, kPartSolid = 7 };
Mesh supportMesh(const std::vector<Support>& supports, int segments = 10, unsigned parts = kPartSolid);

// findSupportPoints + buildSupports.
std::vector<Support> autoSupport(const Mesh& model, const AutoSupportPreset& preset, const SupportCatalog& cat,
                                 double layerHeight, SupportReport* report = nullptr, SupportControl* ctl = nullptr);

}  // namespace rs
