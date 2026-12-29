// The set of models on the build platform: placement, multi-selection, clipboard and undo history.
#pragma once

#include <QElapsedTimer>
#include "Lang.h"
#include <QObject>
#include <QString>
#include <QStringList>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "rs/boolean.h"
#include "rs/job.h"
#include "rs/mesh.h"
#include "rs/meshcut.h"
#include "rs/meshtools.h"
#include "rs/profile.h"
#include "rs/supports.h"

class QJsonObject;

// Supports made for a model. They stay valid while its rotation, scale and height stay as they were; moving the
// model over the plate carries them along.
struct SupportSet {
  std::vector<rs::Support> supports;
  std::shared_ptr<rs::Mesh> mesh;  // world coordinates of the moment they were made
  rs::Vec3 rotationDeg, scale;
  double lift = 0;
  double x = 0, y = 0;             // the model position of that moment
  rs::SupportReport report;
  // A raft under the supports (part of the set: it follows them, and is rebuilt when they change). The footprint is
  // the outline of the model seen from above, in the coordinates of the set.
  bool raft = false;
  double raftThickness = 1, raftMargin = 3;
  int raftShape = 0;        // rs::RaftShape
  double raftChamfer = 0;   // rs::RaftOptions::chamfer, mm
  std::vector<rs::Vec2> footprint;
  // The set as it was before the model went up or down: each new height is counted from it, so that going back gives
  // it back. Null after any other change.
  std::shared_ptr<const SupportSet> unlifted;
  // The same supports rounder, for the screen (what is sliced and exported stays the low-poly `mesh`). Built when
  // first asked for and again when `mesh` has been replaced: copies of a set may carry a stale one.
  std::shared_ptr<rs::Mesh> viewMesh() const;
  // Where the raft begins in viewMesh(): its triangles come last (all of them count when there is none), so the screen
  // can leave it out without another mesh.
  size_t viewRaftFrom() const;
  // What the screen shows of every set (SupportView); slicing and export always take all of `mesh`.
  enum SupportView { ViewAll, ViewNoRaft, ViewTipsBases, ViewTips, ViewTipsMiddles, ViewContacts, ViewLines };
  static inline int view = ViewAll;

 private:
  mutable int viewMade_ = ViewAll;
  mutable size_t viewRaftFrom_ = 0;
  mutable std::shared_ptr<rs::Mesh> view_;
  mutable std::weak_ptr<rs::Mesh> viewOf_;
};

// The mesh of a set: its supports and, when there is one, its raft (appended last; raftFrom gets its first triangle).
std::shared_ptr<rs::Mesh> supportSetMesh(const SupportSet& set, int segments = 10, int view = SupportSet::ViewAll,
                                         size_t* raftFrom = nullptr);
unsigned supportViewParts(int view);  // the rs::kPart* flags a SupportView draws

std::uint64_t newModelId();  // never 0, never repeated in this run

struct ModelItem {
  // Who the model is, whatever its row, plate or undo step: a copy gets its own. Work that runs in the background
  // finds its model by it.
  std::uint64_t id = newModelId();
  QString name;
  QString fileName;                // original file name with extension, for the composition sidecar
  std::shared_ptr<rs::Mesh> base;  // centred in XY, resting on z = 0
  rs::Placement pl;                // position.z is derived (see Scene::recompute)
  double lift = 0;                 // extra height above the platform, mm
  bool visible = true;
  bool selected = false;
  std::shared_ptr<const SupportSet> supports;
  std::shared_ptr<rs::Mesh> solid; // the mesh before hollowing (`base` then has the cavity too); null when not hollow
  double wall = 0;                 // the wall it was hollowed with, mm
  std::vector<rs::DrainHole> holes;     // in the coordinates of `base`
  std::shared_ptr<rs::Mesh> holeMesh;   // their cylinders, null when there are none
  // base turned and scaled, not yet moved: copies (the same mesh, turn and scale) share one, so a plate of copies
  // holds the triangles once
  std::shared_ptr<const rs::Mesh> local;
  rs::Box localBox;  // bounds of `local`
  rs::Box box;       // bounds of world()
  // base with `pl` applied: `local` moved to the position, made when first asked for (picking, supports, a cut) and
  // kept until the model moves; a copy that only stands on the plate holds none
  const rs::Mesh& world() const;
  // what `local` was made from: a move alone (same mesh, turn and scale) keeps it
  std::shared_ptr<rs::Mesh> worldBase;
  rs::Vec3 worldRot, worldScale;
  double worldMinZ = 0;  // lowest point of `local`

  mutable std::shared_ptr<const rs::Mesh> worldCache_;
  mutable rs::Vec3 worldCachePos_;
};

// The visible models of the current plate for slicing: copies (the same shared mesh, height and supports) as one
// shape with the XY offset of each.
std::vector<rs::SliceJobInput::Shape> sliceShapes(const class Scene& scene);

// The one rule for "a copy": the same shared mesh, the same height and the same supports (wherever in XY).
bool sameCopy(const ModelItem& a, const ModelItem& b);

// Models with the same layers: copies have them wherever they stand, so one of them is sliced and counted as many
// times.
struct LoadGroup {
  std::shared_ptr<const rs::Mesh> model;  // ModelItem::local of one of the copies
  double z = 0;                            // where it stands: local moved up by this
  std::shared_ptr<const rs::Mesh> supports;  // its supports (null: none); layer areas do not depend on XY
  int count = 0;
};
// The visible models `take` accepts, grouped by sameCopy.
std::vector<LoadGroup> loadGroups(const class Scene& scene, const std::function<bool(const ModelItem&)>& take);
// The cured area of every layer of the groups together, mm²; nothing when cancelled.
std::vector<float> groupAreas(const std::vector<LoadGroup>& groups, double h, const std::atomic<bool>* cancel);

// world() of a model, added to `to` or as a copy, without keeping it in the model: for whole-plate meshes and work
// on many models at once, which would otherwise leave every copy holding its own moved mesh.
void appendPlaced(rs::Mesh& to, const ModelItem& m);
rs::Mesh placedCopy(const ModelItem& m);
// File names (without extension) for one file per model: characters a file name cannot hold become '_', an empty
// name becomes "model", repeats (case aside, as on Windows) get _2, _3, ...
QStringList uniqueFileStems(const QStringList& names);

// One end of a measurement: a point fixed on a model (it moves, turns and scales with it; `base` tells whether the model
// is still the same one), or a point of the plate floor (model -1).
struct MeasureEnd {
  int model = -1;
  std::shared_ptr<rs::Mesh> base;
  rs::Vec3 p;  // in the mesh of the model, or in the world for the floor
};
struct Measurement {
  MeasureEnd a, b;
  int plate = 0;
};

// The silhouettes, seen from above on a 0.5 mm grid, of the selected models (supports included) and of the other
// visible models of the plate: says whether moving the selection by (dx, dy) makes the two touch. Heights are not
// compared: a resin plate has nothing standing over anything else.
class OverlapGuard {
 public:
  bool hits(double dx, double dy) const;

 private:
  friend class Scene;
  double x0_ = 0, y0_ = 0;
  int w_ = 0, h_ = 0;
  std::vector<uint8_t> others_;
  std::vector<rs::Vec2> moving_;  // centres of the cells of the selection
};

class Scene : public QObject {
  Q_OBJECT
 public:
  int count() const { return static_cast<int>(items_.size()); }
  ModelItem& at(int i) { return items_[static_cast<size_t>(i)]; }
  const ModelItem& at(int i) const { return items_[static_cast<size_t>(i)]; }

  // --- selection: `selected()` is the primary model (the one the numeric fields show)
  int selected() const { return sel_; }
  std::vector<int> selection() const;
  int selectedCount() const;
  void select(int i);  // only model i, or nothing for -1
  void toggleSelect(int i);
  void selectAll();
  void setSelection(const std::vector<int>& rows);
  // Bounds of the visible selected models (invalid when there are none).
  rs::Box selectionBox() const;

  // --- content
  int add(const QString& name, rs::Mesh mesh, const QString& fileName = {});
  int duplicate(int i);
  void duplicateSelected();
  void remove(int i);
  void removeSelected();
  void clear();
  int rowOf(std::uint64_t id) const;  // of the model with this ModelItem::id on the current plate; -1 when not there
  void copySelection();
  bool hasClipboard() const { return !clipboard_.empty(); }
  int paste();
  // Copies of the whole selection on an nx x ny grid (the original stays in cell 0,0); the step is the size of
  // the selection plus the gaps. Makes at most `sum` copies, fills the grid row by row, returns how many.
  int copyArray(int nx, int ny, double gapX, double gapY, int sum);
  // Where copyArray would put the copies: the shift of each from the selection, nothing made (the live preview).
  std::vector<rs::Vec3> copyArrayOffsets(int nx, int ny, double gapX, double gapY, int sum) const;
  // Where fillPlatform would put every cell of its grid, the original's first (it moves to the centred set too).
  std::vector<rs::Vec3> fillOffsets(double platformX, double platformY, double gap, double margin, double cx = 0,
                                    double cy = 0, int maxCopies = std::numeric_limits<int>::max()) const;
  // Fills the platform (centred, `margin` kept free at the edges) with copies of the selection on a grid with the
  // given gap, then centres the whole set. Returns the number of copies made (0 when not even two fit).
  // The filled set is centred on (cx, cy): the middle of the usable part of the plate.
  // At most `maxCopies` copies (the film load can allow fewer than the plate holds).
  int fillPlatform(double platformX, double platformY, double gap, double margin, double cx = 0, double cy = 0,
                   int maxCopies = std::numeric_limits<int>::max());
  // How many copies fillPlatform would make for the current selection.
  int fillCount(double platformX, double platformY, double gap, double margin,
                int maxCopies = std::numeric_limits<int>::max()) const;
  // Cuts model i with the plane through `point` (world coordinates) with the given normal: the parts it keeps replace
  // the model (one undo step), each closed by a cap and resting on the platform where it stood; when both are kept
  // and would overlap seen from above, the lower one moves aside. Supports and drain holes of the model go (they
  // would not fit the new shapes). Returns the number of models made, 0 when the plane misses the model.
  enum class CutKeep { Both, Above, Below };
  int cutModel(int i, const rs::Vec3& point, const rs::Vec3& normal, CutKeep keep = CutKeep::Both, QString* why = nullptr);
  // The same with the cut worked out elsewhere (rs::cutMesh of the model's world mesh, in the background).
  int applyCut(int i, rs::CutResult cut, CutKeep keep = CutKeep::Both, QString* why = nullptr);
  // Union, difference or intersection of the models in `rows`, worked out elsewhere (rs::booleanMesh, in the
  // background): `primary` is the first operand; the operands are replaced by `result` (one undo step). False when
  // there are fewer than two operands.
  bool replaceByBoolean(const std::vector<int>& rows, int primary, rs::BoolOp op, rs::Mesh result);
  // Replaces model i by its separate pieces (one undo step); returns their number, 1 when it is whole already.
  int splitModel(int i);
  // Call after editing `pl`, `lift` or `visible` of item i.
  void touch(int i);
  void setSelectedVisible(bool on);
  void showAll();
  void mirrorSelected();
  void dropSelectedToPlatform();

  // --- transformations of the whole selection (used by the 3D gizmo)
  void translateSelected(const rs::Vec3& d);
  // Rotates the selection as a rigid group about `anchor` by the world rotation `r`.
  void rotateSelected(const rs::Mat3& r, const rs::Vec3& anchor);
  // What those do to one model (its supports following), also to a copy outside the scene (a preview of a drag).
  static void translateItem(ModelItem& m, const rs::Vec3& d);
  static void rotateItem(ModelItem& m, const rs::Mat3& r, const rs::Vec3& anchor);
  static void scaleItem(ModelItem& m, const rs::Vec3& f, const rs::Vec3& pivot);
  // Scales along the world axes about `pivot` (factors > 0).
  void scaleSelected(const rs::Vec3& f, const rs::Vec3& pivot);

  // --- supports. setSupports is not an undo step by itself (call pushUndo first).
  void setSupports(int i, std::shared_ptr<const SupportSet> s);
  // Removes the supports of the given models (one undo step); returns how many models had some.
  int clearSupports(const std::vector<int>& rows);
  // Where the supports of model i are now: their mesh shifted by this (zero when there are none).
  static rs::Vec3 supportShift(const ModelItem& m);
  // Supports placed by hand, in world coordinates of now (one undo step each).
  void addSupport(int i, const rs::Support& s);
  // Where a symmetrical model i has the point p (world) again: across the middle of the model along its own axis that
  // runs nearest to X (`acrossX`), along the one nearest to Y, and, with both, across the two.
  std::vector<rs::Vec3> mirrorImages(int i, const rs::Vec3& p, bool acrossX, bool acrossY) const;
  rs::Mesh supportWorld(int i) const;
  // The supports of model i in world coordinates of now, and their replacement by another list (one undo step;
  // an empty list removes them). Used to move, resize and delete supports picked by hand.
  // A point `world` of the current plate fixed on model i, or on the floor when `model` is -1. endPosition says where
  // an end is now; false when its model is gone (deleted, replaced by a repaired or hollowed mesh, or another one).
  MeasureEnd anchorEnd(int model, const rs::Vec3& world) const;
  bool endPosition(const MeasureEnd& e, rs::Vec3& world) const;
  std::vector<rs::Support> supportsWorld(int i) const;
  void setSupportList(int i, const std::vector<rs::Support>& world);
  // Braces between the columns of the supports of the given models, replacing the ones there were (one undo step);
  // returns how many bars were made. removeBraces returns how many it took away.
  // `picked` (model, index in its list): when given, bars are made between those supports only and only bars that
  // touch them are taken away; the models are the ones holding them.
  int addBraces(const std::vector<int>& rows, const rs::BraceOptions& o,
                const std::vector<std::pair<int, int>>& picked = {});
  int removeBraces(const std::vector<int>& rows, const std::vector<std::pair<int, int>>& picked = {});
  // A raft under the supports of model i, or none (one undo step). False, and `why` says why, when it cannot be had:
  // no supports on the plate, or the model stands lower than the raft is thick.
  bool setRaft(int i, bool on, double thickness, double margin, QString* why = nullptr,
               rs::RaftShape shape = rs::RaftShape::Hull, double chamfer = 0);

  // --- the solid itself: repair and hollowing replace the mesh of a model (and of nobody else: copies keep theirs
  // unless they are changed too). Not undo steps by themselves (call pushUndo first).
  void setBase(int i, std::shared_ptr<rs::Mesh> base, std::shared_ptr<rs::Mesh> solid = nullptr, double wall = 0);
  // Another file's mesh in place of model i (one undo step): placed as `add` places one (centred in XY, on z = 0),
  // then turned, scaled and raised as the model was. Its supports stay, put on the new surface by rs::snapSupports
  // within `reach` mm; hollowing goes (the new mesh is solid). Returns how many supports went, -1 for no such model.
  int replaceMesh(int i, rs::Mesh mesh, const QString& name, const QString& fileName, double reach = 2.0);

  // --- drain holes. addHole takes the point and the inward direction in world coordinates of now, and the size in
  // mm; afterwards a hole is part of its model and turns, moves and scales with it. One undo step each.
  void addHole(int i, const rs::Vec3& point, const rs::Vec3& inward, double radius, double depth);
  void removeHole(int i, int k);
  // Removes the holes of the given models (one undo step); returns how many models had some.
  int clearHoles(const std::vector<int>& rows);
  // Where the hole k of model i is now, in world coordinates.
  rs::Vec3 holeCenterWorld(int i, int k) const;
  // The holes of the visible models in world coordinates: closed solids taken out of the layers.
  rs::Mesh combinedCuts() const;
  rs::Mesh plateCuts(int p) const;

  // --- project files. `extra` is stored with the project and handed back (the window keeps its printer in it).
  // Loading replaces all plates and starts a new undo history; on failure the scene stays as it was.
  bool saveProject(const QString& path, const QJsonObject& extra, QString* err = nullptr) const;
  bool loadProject(const QString& path, QJsonObject* extra = nullptr, QString* err = nullptr);
  // Loading in two steps: readProject reads and checks the file and may run on any thread, applyProject puts what
  // it read into the scene. readProject returns null (and `err`) on a broken file.
  struct ProjectData;
  static std::shared_ptr<ProjectData> readProject(const QString& path, QString* err = nullptr);
  bool applyProject(const ProjectData& data, QJsonObject* extra = nullptr, QString* err = nullptr);
  // Adds a project to what is open (one undo step): the models of its current plate join the current plate, selected
  // and beside the ones there, its other plates come after ours. False while a batch runs.
  bool importProject(const ProjectData& data, const rs::PrinterProfile& printer, double gap);
  // Moves the models from `first` on together, as they stand, to the side of the older ones when they overlap them: the
  // first side the platform has room at. Not an undo step by itself.
  void placeBeside(int first, const rs::PrinterProfile& printer, double gap);

  // For a drag: built once when it starts, the scene must not change while it is used.
  OverlapGuard overlapGuard() const;

  rs::Mesh combinedWorld(bool selectedOnly = false) const;  // visible (and selected) models with their supports
  rs::Box combinedBox() const;
  // The visible models that hang in the air: lifted, with no supports, touching nothing that stands on the platform or
  // on supports, directly or through others.
  std::vector<int> floating() const;
  using ArrangeAlign = rs::ArrangeAlign;  // the middle of the plate, or against its X (front) or Y (left) side
  void arrange(const rs::PrinterProfile& printer, double gap, std::vector<std::string>* warnings = nullptr,
               ArrangeAlign align = ArrangeAlign::Center);

  // --- undo / redo. Edits that follow each other with the same key within a short time share one step.
  void pushUndo(const QString& coalesceKey = {});
  bool undo();
  bool redo();
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  // Mesh memory the undo history may hold besides the scene itself; the newest step that holds any is always kept.
  static constexpr size_t kUndoMeshBytes = size_t{1} << 30;
  void setUndoMeshBudget(size_t bytes) { undoMeshBytes_ = bytes; }  // tests

  // Several changes made between begin/end produce one undo step and one update.
  void beginBatch();
  void endBatch();

  // --- build plates. A project holds several plates; everything above works on the current one, the others
  // wait with their models as they were. One undo history covers all plates: undoing a change made on
  // another plate switches back to it.
  int plateCount() const { return static_cast<int>(plates_.size()); }
  int currentPlate() const { return plate_; }
  QString plateName(int p) const;
  int plateModelCount(int p) const;  // all models of the plate, hidden ones included
  void setCurrentPlate(int p);       // not an undo step
  int addPlate();                    // a new empty plate, which becomes the current one
  void removePlate(int p);           // the last plate is emptied instead
  void clearAll();                   // a new project: one empty plate (one undo step)
  // Moves the selected models to plate p, shifted by (dx, dy) in the plate's coordinates (0, 0 keeps the place).
  void moveSelectedToPlate(int p, double dx = 0, double dy = 0);
  // How the models of plate p are placed (the current plate's too), for drawing the plates side by side.
  struct PlacedModel {
    std::shared_ptr<rs::Mesh> base;
    rs::Placement pl;  // position.z included
    bool visible = true;
    std::shared_ptr<rs::Mesh> supports;  // drawn shifted by supportShift
    rs::Vec3 supportShift;
    std::shared_ptr<rs::Mesh> holes;     // drawn with the placement of the model
    size_t supportRaftFrom = 0;          // the first triangle of the raft in `supports`
  };
  std::vector<PlacedModel> plateModels(int p) const;
  // The visible models of plate p in world coordinates, and their names (the file names with `fileNames`).
  rs::Mesh plateWorld(int p) const;
  QStringList plateModelNames(int p, bool fileNames = false) const;

 signals:
  void changed();
  void selectionChanged();
  void platesChanged();  // a plate was added, removed or switched, or models moved between plates

 private:
  struct ItemState {
    std::uint64_t id = 0;  // 0: a new model (read from a project file)
    QString name, fileName;
    std::shared_ptr<rs::Mesh> base;
    rs::Placement pl;
    double lift = 0;
    bool visible = true, selected = false;
    std::shared_ptr<const SupportSet> supports;
    std::shared_ptr<rs::Mesh> solid;
    double wall = 0;
    std::vector<rs::DrainHole> holes;
    std::shared_ptr<rs::Mesh> holeMesh;
  };
  struct Plate {
    QString name;
    std::vector<ItemState> items;  // not used for the current plate, whose models live in items_
  };
  struct Snapshot {
    std::vector<Plate> plates;  // the current plate's models included
    int plate = 0;
    int primary = -1;
  };
  std::vector<ItemState> plateItems(int p) const;  // the models of plate p, current or not
  void stashCurrent();                            // items_ -> plates_[plate_]
  QString freePlateName() const;                  // "Стол N" with the first number no plate uses
  void loadPlate(int p);                          // plates_[p] -> items_

  static ItemState stateOf(const ModelItem& m);
  static ModelItem itemOf(const ItemState& s);
  Snapshot capture() const;
  void restore(const Snapshot& s);
  void recompute(int i);
  void fixPrimary();
  void notify(bool content, bool selection);

  std::vector<ModelItem> items_;
  std::vector<Plate> plates_{Plate{lang::tr("plate.first"), {}}};
  int plate_ = 0;
  int sel_ = -1;
  std::vector<ItemState> clipboard_;
  int pasteCount_ = 0;
  std::vector<Snapshot> undo_, redo_;
  size_t undoMeshBytes_ = kUndoMeshBytes;
  QString lastKey_;
  QElapsedTimer keyTimer_;
  int batch_ = 0;
  bool pendingContent_ = false, pendingSelection_ = false;
};
