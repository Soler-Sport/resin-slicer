// 3D view of the build platform and the models on it (OpenGL 3.3 core), with a transform gizmo.
#pragma once

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QRubberBand>
#include <future>
#include <QTimer>
#include <map>
#include <memory>
#include <vector>

#include "Scene.h"

class QPainter;

class QLabel;

class Viewport : public QOpenGLWidget, protected QOpenGLFunctions {
  Q_OBJECT
 public:
  // Which manipulator is drawn on the selection: arrows, rings or scale handles.
  enum class Tool { None, Move, Rotate, Scale };

  explicit Viewport(Scene* scene, QWidget* parent = nullptr);
  ~Viewport() override;

  // Sets the platform and frames all plates.
  void setPrinter(const rs::PrinterProfile& p);
  // 0 default, 1 top, 2 front, 3 left, 4 back, 5 right, 6 bottom, 7 true isometric angles; aimed at the middle of
  // all plates
  void setPreset(int preset);
  // Centres the camera on the visible models.
  void fitAll();

  void setTool(Tool t);
  Tool tool() const { return tool_; }
  // Support editing ("Опоры" mode): a left click on a model asks for a support there, Ctrl+click on a support asks
  // to remove it; the camera works as always. With Ctrl held the support under the cursor is highlighted.
  void setSupportEdit(bool on);
  bool supportEdit() const { return supportEdit_; }
  // Supports picked while editing them: (model, index in its list), sorted.
  const std::vector<std::pair<int, int>>& selectedSupports() const { return supSel_; }
  void clearSupportSelection();
  void selectAllSupports();  // all the supports of the visible models, braces left out
  // The support the drag would leave, shown while the button is down (an empty mesh takes it away).
  void setSupportPreview(const rs::Mesh& m, bool ghost = false);
  void setSupportView(int view);  // SupportSet::SupportView: what of the supports is drawn
  // Triangles marked red over everything (where the repair check found models crossing themselves), world
  // coordinates of the current plate; an empty mesh takes them away.
  void setCrossingMarks(const rs::Mesh& m);
  // Whether the ghost asked for model i at `point` is still the one under the cursor (one that comes late is dropped).
  bool ghostAt(int i, const QVector3D& point) const {
    return supportEdit_ && !supAdvanced_ && ghostModel_ == i && ghostHit_ == point;
  }
  void setSupportPending(bool on) { supPending_ = on; }  // a support waits for the second Alt+click  // ghost: grey, the support a click would put
  // Drain holes: a left click on a model asks for a hole there, Ctrl+click on a hole asks to remove it.
  void setHoleEdit(bool on);
  // The ruler: two clicks on models or on the plate measure a distance, which stays on the view (and follows its models
  // when they move) until it is taken away. Esc drops a started one, then leaves the ruler; Delete takes the last away.
  void setMeasure(bool on);
  bool measuring() const { return measure_; }
  void clearMeasurements();
  int measurementCount() const { return static_cast<int>(measurements_.size()); }
  // The three sizes of the selected models along the edges of their box, as labels on the view.
  void setShowDimensions(bool on);
  bool showDimensions() const { return showDims_; }
  bool holeEdit() const { return holeEdit_; }
  void setXray(bool on);
  bool xray() const { return xray_; }
  void setOrtho(bool on);
  // How the models are drawn: lit, with their triangle edges, as a wireframe, or coloured by how much a face overhangs.
  enum class Shading { Standard, Edges, Wire, Overhangs };
  void setShading(Shading s);
  Shading shading() const { return shading_; }
  // The light on the models, matte as in the reference: Shadow on smooth surfaces, Detail on the bare facets.
  enum class Light { Shadow = 1, Detail = 2 };
  void setLight(Light l);
  Light light() const { return light_; }
  // Off: dragging the selection (mouse or gizmo) stops where its silhouette would run into another model.
  void setFreeOverlap(bool on) { freeOverlap_ = on; }
  bool freeOverlap() const { return freeOverlap_; }
  bool ortho() const { return ortho_; }
  // Axis scale handles scale all three axes together.
  void setUniformScale(bool on) { uniformScale_ = on; }
  // Hides everything above this height (mm) so the inside of the models can be looked at layer by layer;
  // a negative value shows the models whole.
  void setClipHeight(double zMm);
  void setLayerHeight(double mm);  // the layer lines drawn on the models
  void setShowLayers(bool on);     // off: no layer lines or steps, the surface as smooth as the mesh
  // On: with the camera under the plate the rafts fade out, so the bottoms of the models show; from above they come
  // back. Only the screen: slicing and export take them whole.
  void setAutoHideRaft(bool on);
  bool autoHideRaft() const { return autoHideRaft_; }
  // The copying preview: see-through copies of the selected models shifted by each offset (the models' own uploaded
  // meshes, nothing rebuilt); those from `allowed` on are red, past what the film takes. Empty: none.
  void setCopyGhosts(std::vector<rs::Vec3> offsets, int allowed);
  bool preparing() const;          // a big model's vertex data is still being made on another thread
  // The camera orientation: unit vector from the point looked at towards the eye, and the screen's up direction.
  QVector3D eyeDir() const { return eyeDir_; }
  QVector3D upDir() const { return up_; }
  // Text of the 3D scene, drawn by the layer over the view: "Перед" on the front strip of the table and the
  // letters of the origin axes.
  void paintLabels(QPainter& p) const;

 signals:
  void cameraChanged(const QVector3D& eyeDir, const QVector3D& up);
  void picked(int index);
  // Right click without turning the camera: plate under the cursor (-1 outside all plates).
  void plateMenuRequested(int plate, const QPoint& globalPos);
  // Support editing: a click on model `index` at `point` (world) whose surface faces `normal`.
  // thin: with Ctrl, the thinnest support; anySurface: with Alt, on any surface, another support included.
  void supportAddRequested(int index, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface);
  // Alt+click on the plate (or, `onSupport`, on a support): the foot of the support just put goes there
  void supportFootRequested(const QVector3D& at, bool onSupport);
  void supportFootGhostRequested(const QVector3D& at, bool onSupport);
  void supportPendingCancelled();
  // Alt+drag of a support: its foot to `at` on the plate or (`onSupport`) into another support; the tip stays.
  // `commit` false while the button is down.
  // `from`: where it was grabbed (a brace: the end nearer to it goes).
  void supportBaseRequested(int index, int support, const QVector3D& from, const QVector3D& at, bool onSupport,
                            bool commit);  // right click, Esc or Alt let go while a support waits  // Alt over the plate or a support
  // Alt+click on a support (at `at` on it, surface facing `normal`): the tip of a new support, or the foot of the one
  // waiting for its second click
  void supportAltClicked(int index, int support, const QVector3D& at, const QVector3D& normal);
  // A picked support dragged so that its tip lands at `point` (world) on its model, whose surface faces `normal`.
  void supportMoveRequested(int index, int support, const QVector3D& point, const QVector3D& normal);
  // A picked support is being dragged and the cursor is over its model: where its tip would land now.
  void supportPreviewRequested(int index, int support, const QVector3D& point, const QVector3D& normal);
  // A point of the picked support (0 tip, 1 end of the tip cone, 2 knee, 3 foot on the model) dragged by its gizmo to
  // `pos` (world); `handle` is the gizmo axis (0 X, 1 Y, 2 Z, 3 XY, 5 XZ, 6 YZ), `commit` false while the button is down.
  void supportTipRequested(int index, int support, int point, const QVector3D& pos, int handle, bool commit);
  // The cursor is over a surface a click would put a support on: ask for its ghost (same flags as supportAddRequested).
  void supportGhostRequested(int index, const QVector3D& point, const QVector3D& normal, bool thin, bool anySurface);
  void supportDeleteRequested();  // Delete pressed with supports picked
  void supportSelectionChanged();
  void measureModeChanged(bool on);
  void measured(const QString& text);  // a distance was just measured
  void holeAddRequested(int index, const QVector3D& point, const QVector3D& normal);
  void holeRemoveRequested(int index, int hole);
  // Live readout while a gizmo handle is dragged; empty when the drag ends.
  void gizmoInfo(const QString& text);

 protected:
  void initializeGL() override;
  void resizeGL(int w, int h) override;
  void paintGL() override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;
  void keyReleaseEvent(QKeyEvent* e) override;
  void refreshHover();
  bool baseTarget(const QPoint& p, QVector3D& at, bool& onSupport) const;
  void leaveEvent(QEvent* e) override;

 private:
  struct Gpu {
    std::unique_ptr<QOpenGLBuffer> vbo;
    int vertices = 0;
  };
  struct Ray {
    QVector3D origin, dir;
  };
  struct Part {
    QVector4D color;
    std::vector<float> v;
  };
  struct Drag {
    bool active = false, moved = false;
    int handle = -1;
    Tool tool = Tool::None;
    bool support = false;  // moves the tip of a picked support instead of the models
    int supModel = -1, supIndex = -1, supPoint = 0;
    QVector3D anchor, pivot, axis, u, v, hit0;
    QPointF center2d;
    double s0 = 0, ang0 = 0, lastAng = 0, accum = 0, d0 = 1, len = 1, minZ = 0;
    // result so far
    QVector3D delta;
    double degrees = 0;
    QVector3D factors{1, 1, 1};
  };

  // The plates lie side by side as in OrcaSlicer, in rows of ceil(sqrt(n)). The camera works in the coordinates
  // of the current plate; plate p is drawn shifted by plateShift(p) = its place minus the current plate's place.
  QVector3D platePlace(int p) const;
  QVector3D plateShift(int p) const { return platePlace(p) - platePlace(scene_->currentPlate()); }
  int plateAt(const QPoint& pos) const;  // the plate under the cursor (on the ground), -1 outside all
  int plateAtPoint(const QVector3D& ground) const;
  QVector3D allPlatesCenter() const;      // in the current plate's coordinates
  float allPlatesDist() const;            // camera distance that frames all plates
  void platesChanged();                   // keeps the camera still when the current plate changes
  // Ends a move of the selection by `delta`: dropped on another plate it moves there.
  void commitMove(const QVector3D& delta);

  void rebuild();
  Gpu upload(const std::vector<float>& data);
  // Both draw the vertices from `first` on, `count` of them (all the rest when negative).
  void draw(const Gpu& g, GLenum mode, const QVector4D& color, bool flat, int first = 0, int count = -1);
  // Draws a solid in the current shading; `surface` is false for what the overhang colours say nothing about (supports).
  void drawSolid(const Gpu& g, const QVector4D& color, bool surface = true, int first = 0, int count = -1);
  // How much of the rafts is drawn: 1 with the eye above the plate, fading to 0 a little way under it.
  float raftAlpha() const;
  bool autoHideRaft_ = true;
  // The move a drag may make towards `wanted` from `last`: all of it, or sliding along what it runs into.
  QVector3D limitMove(const QVector3D& wanted, const QVector3D& last);
  QMatrix4x4 drawMatrix(const ModelItem& it) const;  // the placement to draw a model with, including a running drag
  const Gpu* supportGpu(const ModelItem& it);  // the uploaded supports of a model, if any
  QMatrix4x4 supportMatrix(const ModelItem& it) const;
  QMatrix4x4 viewMatrix() const;
  QMatrix4x4 projMatrix() const;
  QVector3D eyePos() const;
  Ray rayAt(const QPoint& p) const;
  int pick(const QPoint& p) const;

  // gizmo
  bool gizmoAnchor(QVector3D& a) const;
  bool supportGizmoAnchor(QVector3D& a) const;  // the chosen point of the one picked support (it has the move gizmo)
  struct SupPoint {
    int model, index, id;  // the support and which of its points (0 tip, 1 end of the tip cone, 2 knee, 3 foot)
    QVector3D w;           // world
  };
  std::vector<std::pair<int, QVector3D>> supportPointsOf(int model, int index) const;  // none for braces
  std::vector<std::pair<int, QVector3D>> pickedSupportPoints() const;  // those of the one picked support (advanced mode)
  std::vector<SupPoint> shownSupportPoints() const;  // the picked support's and the one under the cursor's
  bool supportPointAt(const QPoint& p, int& model, int& index, int& id, double reach = 11) const;  // shown point near the cursor
  int advModel_ = -1, advSup_ = -1;  // the support under the cursor in advanced mode
  // Parts of the picked support (tip arm, middle, column): the one under the cursor lights up, a click puts the gizmo
  // on its joint. a and b are its ends, radius the one to draw the light with; returns the id of the joint, -1 if none.
  int supportPartAt(const QPoint& p, QVector3D& a, QVector3D& b, float& radius) const;
  void setAdvanced(bool on);  // the advanced editing of supports on and off (Space), with its hint
  int advPartId_ = -1;
  QVector3D advPartA_, advPartB_;
  float advPartR_ = 0;
  QLabel* advHint_ = nullptr;
  bool supPrevGhost_ = false;
  int ghostModel_ = -1;
  QVector3D ghostHit_;
  bool supPending_ = false;
  bool supAdvanced_ = false;                  // Space: the points of a picked support and their gizmo
  int supPoint_ = 0;                          // the point of the picked support the gizmo sits on
  Tool gizmoTool() const { QVector3D a; return supportGizmoAnchor(a) ? Tool::Move : tool_; }
  float gizmoLen(const QVector3D& anchor) const;
  QPointF project(const QMatrix4x4& vp, const QVector3D& w) const;
  int hitTest(const QPoint& p) const;
  void buildGizmo(std::vector<Part>& parts) const;
  void drawGizmo();
  void beginDrag(int handle, const QPoint& pos);
  void updateDrag(const QPoint& pos, Qt::KeyboardModifiers mods);
  // While a turn, a scale or a change of height is dragged, the supports of the models are made anew in the
  // background as the release will make them (one at a time, the latest drag state next), and drawn on the models.
  struct LiveSupport {
    int model = -1;
    std::shared_ptr<const SupportSet> set;  // null: none left
    QMatrix4x4 toModel;                     // from where they stand to the model as it is drawn before the release
    Gpu gpu;
  };
  std::vector<LiveSupport> live_;
  std::future<std::vector<LiveSupport>> liveFut_;
  int liveGen_ = 0, liveFutGen_ = 0;  // a drag ended meanwhile: what is still being made is thrown away
  bool liveAgain_ = false;
  QTimer* liveTick_ = nullptr;
  void liveSupports();
  void liveHarvest();
  void liveClear();
  const LiveSupport* liveOf(int model) const;
  void endDrag(bool commit);

  // Dragging a model itself over the platform (left button on a model) and the selection rectangle.
  struct ModelDrag {
    bool pending = false, active = false;
    QVector3D hit0, delta;
    double planeZ = 0;
  };
  // withSupports: the supports of the models count as surfaces too (the owner of the support is returned)
  int pickHit(const QPoint& p, QVector3D* hit, QVector3D* normal = nullptr, int* triangle = nullptr,
              bool withSupports = false) const;
  // A mouse move with no button held asks the same pick several times: within it, each is worked out once.
  struct PickMemo {
    bool on = false, have = false, withSupports = false;
    QPoint p;
    int model = -1, triangle = -1;
    QVector3D hit, normal;
  };
  mutable PickMemo pickMemo_;
  // Boxes around runs of triangles of a placed model, so a pick skips the runs the ray misses. The placed mesh
  // follows from the mesh and its placement alone: the boxes are kept while both stay the same.
  struct PickChunks {
    std::weak_ptr<const rs::Mesh> local;  // ModelItem::local, shared by copies
    std::vector<rs::Box> boxes;
    rs::Box whole;  // all of them: a ray that misses it skips the mesh without going over its runs
  };
  mutable std::vector<PickChunks> pickChunks_;
  const PickChunks& pickChunksOf(const std::shared_ptr<const rs::Mesh>& mesh) const;
  // The support of the current plate drawn nearest under the cursor: model and index in its list; false if none.
  bool pickSupport(const QPoint& p, int& model, int& index, std::pair<int, int> skip = {-1, -1}) const;
  // The hole of the current plate whose centre is nearest the cursor on screen; false if none is close.
  bool pickHole(const QPoint& p, int& model, int& index) const;
  bool holeEdit_ = false;
  bool supportEdit_ = false;
  bool measure_ = false, measureHaveA_ = false, measureHoverOk_ = false, showDims_ = false;
  MeasureEnd measureA_;
  rs::Vec3 measureHover_;
  std::vector<Measurement> measurements_;
  int measurePlates_ = 1;  // how many plates there were when the measurements were made
  // What the cursor is over for the ruler: a point of a model (snapped to a corner of the triangle under it when one
  // is within a few pixels) or of the plate floor.
  bool measureTarget(const QPoint& pos, MeasureEnd& end, rs::Vec3& world) const;
  Gpu supPrevGpu_;
  Gpu crossGpu_;  // setCrossingMarks
  Gpu uploadMesh(const rs::Mesh& m);  // flat-shaded triangles of a mesh
  std::vector<std::pair<int, int>> supSel_;        // picked supports
  std::vector<std::pair<int, Gpu>> supSelGpu_;     // their geometry per model, rebuilt when it changed
  bool supSelDirty_ = true;
  struct SupDrag {
    bool pending = false;
    int model = -1, index = -1;
    bool base = false;  // Alt or Ctrl on it: a click puts a support on it; with Alt a drag moves its foot
    bool drag = false;
    QVector3D at, normal;
  } supDrag_;
  void setSupportSelection(std::vector<std::pair<int, int>> sel);
  Shading shading_ = Shading::Standard;
  void (QOPENGLF_APIENTRY* polygonMode_)(GLenum, GLenum) = nullptr;
  bool freeOverlap_ = true;
  std::unique_ptr<OverlapGuard> guard_;  // of the drag in progress
  bool guardStartsClear_ = true;         // models overlapping when the drag began may be moved apart freely
  std::vector<float> selBoxData_;  // what selBox_ holds now
  Gpu selBox_;  // corner marks of the bounding boxes of the selected models, rebuilt every frame
  // the faces of a model that lie on the plate (drawn green), relative to its position: copies (the same mesh,
  // turn, scale and height) share one buffer, made once and not again after a move
  struct BottomGpu {
    std::weak_ptr<rs::Mesh> owner;
    Gpu gpu;
  };
  std::map<QString, BottomGpu> bottomCache_;
  std::vector<const Gpu*> bottomGpu_;  // per model of the current plate, into bottomCache_; null: none on the plate
  void updateModelDrag(const QPoint& pos, Qt::KeyboardModifiers mods);
  void endModelDrag(bool commit);
  void finishBand(Qt::KeyboardModifiers mods);
  bool previewOn() const { return (drag_.active && drag_.moved) || mdrag_.active; }

  ModelDrag mdrag_;
  QRubberBand* band_ = nullptr;
  bool banding_ = false;

  Scene* scene_;
  rs::PrinterProfile printer_;
  bool dirty_ = true;
  bool glReady_ = false;

  QOpenGLShaderProgram prog_;
  QOpenGLVertexArrayObject vao_;
  Gpu originAxis_[3];  // X, Y and Z arrows in the front left corner of the platform
  Gpu frame_, frameBorder_;  // the front strip of the table that carries the "Перед" label
  QWidget* labels_ = nullptr;  // transparent layer over the view that draws the text
  Gpu usable_;  // dashed outline of the usable part of the plate, when the printer sets one
  Gpu platform_, grid_, border_, volume_, cap_;  // cap_: a big flat quad that fills the section at the layer slider
  struct BaseGpu {
    std::weak_ptr<rs::Mesh> owner;  // detects a freed mesh whose address was reused
    Gpu gpu;  // smooth vertex normals; the facets come from the shader (faceNormals)
    std::future<std::vector<float>> pending;  // a big mesh: its vertex data is made on another thread, drawn once ready
  };
  std::vector<std::future<std::vector<float>>> dropped_;  // of meshes removed while still being made
  void releaseDropped();
  void uploadPrepared();  // the meshes whose vertex data has come since the last frame
  std::map<const rs::Mesh*, BaseGpu> baseGpu_;
  Light light_ = Light::Shadow;

  // The camera turns freely about all three axes (it can go over the top and under the plate): its orientation is
  // a direction and an up vector, not angles. setAngles sets it from a yaw around Z and a pitch above the ground.
  void setAngles(float yawDeg, float pitchDeg);
  QVector3D eyeDir_{0, -1, 0}, up_{0, 0, 1};
  float dist_ = 900.f;
  QVector3D pivot_;  // what a right-button drag turns the camera around: the model point under the cursor
  QVector3D target_{0, 0, 0};
  QVector3D lastPlace_;  // the place of the current plate when the view last saw it
  int lastPlateCount_ = 1;
  QPoint lastPos_, pressPos_;
  bool moved_ = false;
  bool xray_ = false, ortho_ = false, uniformScale_ = true;
  float clipZ_ = 1e9f;
  float layerH_ = 0.f;
  bool showLayers_ = true;

  Tool tool_ = Tool::None;
  std::vector<rs::Vec3> copyGhosts_;
  int copyGhostsAllowed_ = 0;
  int hover_ = -1;
  Drag drag_;
  QMatrix4x4 preview_;  // applied to the selected models while a gizmo drag is in progress
};
