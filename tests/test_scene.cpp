// Tests of the GUI scene model (selection, undo, gizmo transformations) without any widgets.
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <cmath>
#include <cstdio>

#include "Scene.h"
#include "rs/supports.h"
#include "Lang.h"
#include "test_main.h"

namespace {

QString name(int i) { return QString("m%1").arg(i); }

int addBox(Scene& s, double size = 20.0) { return s.add(name(s.count()), rs::Mesh::makeBox(size, size, size)); }

double dist(const rs::Vec3& a, const rs::Vec3& b) { return rs::length(a - b); }

// World vertices of model i, in file order.
const std::vector<rs::Vec3>& verts(const Scene& s, int i) { return s.at(i).world().v; }

}  // namespace

TEST(cutting_and_splitting_models) {
  Scene s;
  const int a = addBox(s, 20);
  s.at(a).pl.position.x = 40;
  s.touch(a);
  CHECK(s.cutModel(a, {0, 0, 100}, {0, 0, 1}) == 0);  // misses
  CHECK(s.count() == 1);

  CHECK(s.cutModel(a, {40, 0, 8}, {0, 0, 1}) == 2);
  CHECK(s.count() == 2 && s.selectedCount() == 2);
  const rs::Box top = s.at(0).box, bottom = s.at(1).box;
  CHECK(std::fabs(top.size().z - 12) < 1e-9 && std::fabs(bottom.size().z - 8) < 1e-9);
  CHECK(std::fabs(top.mn.z) < 1e-9 && std::fabs(bottom.mn.z) < 1e-9);  // both rest on the platform
  CHECK(top.mx.x <= bottom.mn.x || bottom.mx.x <= top.mn.x);          // and do not overlap from above
  CHECK(std::fabs(top.center().x - 40) < 1e-9);                       // the first stays where the model stood
  s.undo();
  CHECK(s.count() == 1 && std::fabs(s.at(0).box.size().z - 20) < 1e-9);  // one undo step brings the model back

  CHECK(s.cutModel(0, {40, 0, 8}, {0, 0, 1}, Scene::CutKeep::Above) == 1);
  CHECK(s.count() == 1 && std::fabs(s.at(0).box.size().z - 12) < 1e-9);

  // two separate boxes in one model fall apart
  Scene t;
  rs::Mesh two = rs::Mesh::makeBox(10, 10, 10);
  rs::Mesh other = rs::Mesh::makeBox(6, 6, 6);
  other.translate({30, 0, 0});
  two.append(other);
  t.add("two", two);
  CHECK(t.splitModel(0) == 2);
  CHECK(t.count() == 2 && std::fabs(t.at(0).box.size().x - 10) < 1e-9 && std::fabs(t.at(1).box.size().x - 6) < 1e-9);
  CHECK(std::fabs(t.at(1).box.center().x - t.at(0).box.center().x - 30) < 1e-9);  // they keep their places
  CHECK(t.splitModel(0) == 1 && t.count() == 2);

  // parts stacked above each other are put side by side, not left inside one another
  Scene u;
  rs::Mesh tower = rs::Mesh::makeBox(10, 10, 10);
  rs::Mesh roof = rs::Mesh::makeBox(10, 10, 10);
  roof.translate({0, 0, 20});
  tower.append(roof);
  u.add("tower", tower);
  CHECK(u.splitModel(0) == 2);
  const rs::Box p = u.at(0).box, q = u.at(1).box;
  CHECK(p.mx.x <= q.mn.x || q.mx.x <= p.mn.x);
}

TEST(boolean_models_replace_the_operands_by_one) {
  Scene s;
  const int a = addBox(s, 20);
  const int b = addBox(s, 20);
  s.at(b).pl.position.x = 10;
  s.touch(b);
  const int c = addBox(s, 5);  // not in the operation
  s.at(c).pl.position.x = 100;
  s.touch(c);
  const rs::Mesh diff = rs::booleanMesh(s.at(a).world(), s.at(b).world(), rs::BoolOp::Difference);
  CHECK(!s.replaceByBoolean({a}, a, rs::BoolOp::Difference, diff));  // one model is not enough
  CHECK(s.replaceByBoolean({a, b}, a, rs::BoolOp::Difference, diff));
  CHECK(s.count() == 2 && s.selectedCount() == 1);
  const ModelItem& r = s.at(1);
  CHECK(std::fabs(r.world().volume() - 4000) < 1e-3);
  CHECK(std::fabs(r.box.mn.x + 10) < 1e-9 && std::fabs(r.box.mx.x) < 1e-9);  // the left half of a stays in place
  CHECK(std::fabs(s.at(0).box.size().x - 5) < 1e-9);                          // the third model is untouched
  s.undo();
  CHECK(s.count() == 3);
}

TEST(selection_rules) {
  Scene s;
  for (int i = 0; i < 3; ++i) addBox(s);
  CHECK(s.count() == 3);
  CHECK(s.selectedCount() == 1 && s.selected() == 2);  // a new model is the only selected one

  s.selectAll();
  CHECK(s.selectedCount() == 3);
  s.toggleSelect(0);
  CHECK(s.selectedCount() == 2 && !s.at(0).selected);
  s.toggleSelect(0);
  CHECK(s.at(0).selected && s.selected() == 0);  // the last toggled-on model becomes primary

  s.select(1);
  CHECK(s.selectedCount() == 1 && s.selected() == 1);
  s.select(-1);
  CHECK(s.selectedCount() == 0 && s.selected() == -1);

  s.setSelection({0, 2});
  CHECK(s.selectedCount() == 2 && s.selected() == 2);
  s.removeSelected();
  CHECK(s.count() == 1);
}

TEST(undo_redo_restores_everything) {
  Scene s;
  addBox(s);
  CHECK(s.canUndo());
  s.undo();
  CHECK(s.count() == 0 && !s.canUndo() && s.canRedo());
  s.redo();
  CHECK(s.count() == 1 && s.selected() == 0);

  s.translateSelected({10, 5, 0});
  CHECK(std::fabs(s.at(0).pl.position.x - 10) < 1e-9);
  s.undo();
  CHECK(std::fabs(s.at(0).pl.position.x) < 1e-9);
  CHECK(std::fabs(s.at(0).box.center().x) < 1e-9);  // world mesh rebuilt, not just the numbers
  s.redo();
  CHECK(std::fabs(s.at(0).box.center().x - 10) < 1e-9);

  s.removeSelected();
  CHECK(s.count() == 0);
  s.undo();
  CHECK(s.count() == 1 && s.at(0).selected);

  // a new edit drops the redo history
  s.undo();
  s.translateSelected({1, 0, 0});
  CHECK(!s.canRedo());
}

TEST(undo_coalesces_same_key) {
  Scene s;
  addBox(s);
  s.pushUndo("fields");
  s.at(0).pl.position.x = 1;
  s.touch(0);
  s.pushUndo("fields");  // within the time window: same step
  s.at(0).pl.position.x = 2;
  s.touch(0);
  s.undo();
  CHECK(std::fabs(s.at(0).pl.position.x) < 1e-9);  // both edits undone together
}

TEST(batch_is_one_step_one_signal) {
  Scene s;
  int changed = 0;
  QObject::connect(&s, &Scene::changed, [&] { ++changed; });
  s.beginBatch();
  for (int i = 0; i < 5; ++i) addBox(s);
  CHECK(changed == 0);
  s.endBatch();
  CHECK(changed == 1 && s.count() == 5);
  s.undo();
  CHECK(s.count() == 0);  // the whole batch in one undo
}

TEST(translate_clamps_lift_at_platform) {
  Scene s;
  addBox(s);
  s.translateSelected({0, 0, 7});
  CHECK(std::fabs(s.at(0).lift - 7) < 1e-9 && std::fabs(s.at(0).box.mn.z - 7) < 1e-9);
  s.translateSelected({0, 0, -100});
  CHECK(s.at(0).lift == 0 && std::fabs(s.at(0).box.mn.z) < 1e-9);
}

TEST(rotate_group_is_rigid_about_anchor) {
  Scene s;
  addBox(s);
  addBox(s);
  s.at(1).pl.position.x = 50;
  s.touch(1);
  s.selectAll();
  const std::vector<rs::Vec3> old0 = verts(s, 0), old1 = verts(s, 1);
  const rs::Vec3 anchor{10, 0, 10};
  const rs::Mat3 r = rs::Mat3::rotationZ(90);
  s.rotateSelected(r, anchor);
  for (size_t k = 0; k < old0.size(); ++k) {
    CHECK(dist(verts(s, 0)[k], r.apply(old0[k] - anchor) + anchor) < 1e-6);
    CHECK(dist(verts(s, 1)[k], r.apply(old1[k] - anchor) + anchor) < 1e-6);
  }
}

// Rotations about different world axes in a row (their Euler angles do not commute) must still equal the
// product of the world rotations; this also exercises the gimbal-lock branch (Y = 90 degrees). The model is
// dropped back onto the platform after every step, so the pose is checked through edge vectors and
// pairwise distances, which do not depend on the position.
TEST(rotate_sequence_matches_world_rotations) {
  Scene s;
  addBox(s, 30);
  s.at(0).pl.position = {5, -7, 0};
  s.touch(0);
  const std::vector<rs::Vec3> start = verts(s, 0);
  const rs::Vec3 anchor{5, -7, 15};
  const double steps[][2] = {{0, 30}, {1, 40}, {2, 25}, {0, -70}, {1, 90}, {2, 33}, {0, 12}};
  rs::Mat3 total;
  for (const auto& st : steps) {
    const rs::Mat3 r = st[0] == 0   ? rs::Mat3::rotationX(st[1])
                       : st[0] == 1 ? rs::Mat3::rotationY(st[1])
                                    : rs::Mat3::rotationZ(st[1]);
    s.rotateSelected(r, anchor);
    total = r * total;
  }
  const std::vector<rs::Vec3>& now = verts(s, 0);
  for (size_t a = 0; a < now.size(); ++a)
    for (size_t b = a + 1; b < now.size(); ++b)
      CHECK(std::fabs(dist(now[a], now[b]) - dist(start[a], start[b])) < 1e-6);
  for (size_t k : {size_t{1}, size_t{3}, size_t{4}}) {
    const rs::Vec3 got = now[k] - now[0], want = total.apply(start[k] - start[0]);
    CHECK(dist(got, want) < 1e-6);
  }
  CHECK(std::fabs(s.at(0).box.mn.z) < 1e-9);  // lowest point back on the platform
}

TEST(scale_about_pivot_keeps_platform_contact) {
  Scene s;
  addBox(s, 20);
  s.scaleSelected({2, 2, 2}, {0, 0, 0});
  CHECK(std::fabs(s.at(0).box.size().x - 40) < 1e-6 && std::fabs(s.at(0).box.size().z - 40) < 1e-6);
  CHECK(std::fabs(s.at(0).box.mn.z) < 1e-9);

  // pivot away from the model: its centre moves with the scale
  s.scaleSelected({0.5, 0.5, 0.5}, {10, 0, 0});
  CHECK(std::fabs(s.at(0).box.size().x - 20) < 1e-6);
  CHECK(std::fabs(s.at(0).box.center().x - 5) < 1e-6);  // 10 + 0.5 * (0 - 10)

  // per-axis factor
  s.scaleSelected({1, 1, 3}, {0, 0, 0});
  CHECK(std::fabs(s.at(0).box.size().z - 60) < 1e-6);
}

TEST(copy_paste_duplicate_delete) {
  Scene s;
  addBox(s);
  addBox(s);
  s.selectAll();
  s.copySelection();
  CHECK(s.hasClipboard());
  CHECK(s.paste() == 2 && s.count() == 4);
  CHECK(s.selectedCount() == 2 && !s.at(0).selected && s.at(2).selected && s.at(3).selected);
  CHECK(s.at(2).box.center().x > s.at(0).box.center().x);  // pasted copies are offset
  const rs::Box before = s.selectionBox();
  s.duplicateSelected();
  CHECK(s.count() == 6 && s.selectedCount() == 2);
  // the copies stand next to the whole selection, none on a model that was there
  CHECK(s.selectionBox().mn.x > before.mx.x);
  s.undo();
  CHECK(s.count() == 4);
  s.selectAll();
  s.removeSelected();
  CHECK(s.count() == 0 && s.selected() == -1);
}

TEST(copy_array_fills_the_grid_without_overlap) {
  Scene s;
  addBox(s, 20);
  // 3 x 2 grid, gap 4: five copies, the original stays in the first cell
  CHECK(s.copyArray(3, 2, 4, 4, 100) == 5);
  CHECK(s.count() == 6);
  for (int i = 0; i < s.count(); ++i) {
    CHECK(s.at(i).selected);
    for (int j = i + 1; j < s.count(); ++j) {
      const rs::Box &a = s.at(i).box, &b = s.at(j).box;
      const bool apart = a.mx.x + 3.99 < b.mn.x || b.mx.x + 3.99 < a.mn.x || a.mx.y + 3.99 < b.mn.y || b.mx.y + 3.99 < a.mn.y;
      CHECK(apart);
    }
  }
  // the sum limits the number of copies
  Scene t;
  addBox(t, 10);
  CHECK(t.copyArray(5, 5, 1, 1, 7) == 7 && t.count() == 8);
  CHECK(t.copyArray(0, 5, 1, 1, 7) == 0);
  t.undo();  // one step for the whole array
  CHECK(t.count() == 8 - 7);
}

TEST(fill_platform_with_copies) {
  Scene s;
  addBox(s, 20);
  // 218.88 x 122.88 mm platform, 5 mm margin, 2 mm gap: 9 x 5 cells, 44 copies next to the original
  CHECK(s.fillCount(218.88, 122.88, 2, 5) == 44);
  CHECK(s.fillPlatform(218.88, 122.88, 2, 5) == 44);
  CHECK(s.count() == 45);
  const rs::Box all = s.combinedBox();
  CHECK(std::fabs(all.center().x) < 1e-6 && std::fabs(all.center().y) < 1e-6);  // centred
  CHECK(all.mn.x >= -218.88 / 2 + 5 - 1e-6 && all.mx.x <= 218.88 / 2 - 5 + 1e-6);
  CHECK(all.mn.y >= -122.88 / 2 + 5 - 1e-6 && all.mx.y <= 122.88 / 2 - 5 + 1e-6);
  // a model that does not fit twice makes no copies
  Scene t;
  addBox(t, 120);
  CHECK(t.fillPlatform(218.88, 122.88, 2, 5) == 0 && t.count() == 1);
  s.undo();
  CHECK(s.count() == 1);  // one undo step for the whole fill

  // the film takes only 20 more: of the 9 x 5 grid the largest whole rectangle within 21 models, 7 x 3
  CHECK(s.fillCount(218.88, 122.88, 2, 5, 20) == 20);
  CHECK(s.fillPlatform(218.88, 122.88, 2, 5, 0, 0, 20) == 20 && s.count() == 21);
  const rs::Box rect = s.combinedBox();
  CHECK(std::fabs(rect.size().x - (7 * 20 + 6 * 2)) < 1e-6 && std::fabs(rect.size().y - (3 * 20 + 2 * 2)) < 1e-6);
  s.undo();
  CHECK(s.fillCount(218.88, 122.88, 2, 5, 0) == 0);  // none allowed: none made
}

// The X side: rows along X against the front edge; the Y side: a column along Y against the left edge.
TEST(arrange_to_a_side_of_the_plate) {
  constexpr double kGap = 3, kTol = 1e-6;
  const rs::PrinterProfile p;
  double ax0, ay0, ax1, ay1;
  p.usableArea(ax0, ay0, ax1, ay1);
  rs::Box at[3];
  const Scene::ArrangeAlign aligns[3] = {Scene::ArrangeAlign::Center, Scene::ArrangeAlign::XSide,
                                         Scene::ArrangeAlign::YSide};
  for (int k = 0; k < 3; ++k) {
    Scene s;
    for (int i = 0; i < 4; ++i) addBox(s, 15);
    s.arrange(p, kGap, nullptr, aligns[k]);
    at[k] = s.combinedBox();
  }
  CHECK(std::fabs(at[0].center().x - (ax0 + ax1) / 2) < kTol && std::fabs(at[0].center().y - (ay0 + ay1) / 2) < kTol);
  constexpr double kRow = 4 * 15 + 3 * kGap;  // four 15 mm boxes in one row or column
  CHECK(std::fabs(at[1].mn.y - ay0) < kTol && std::fabs(at[1].center().x - at[0].center().x) < kTol);
  CHECK(std::fabs(at[1].size().x - kRow) < kTol && std::fabs(at[1].size().y - 15) < kTol);
  CHECK(std::fabs(at[2].mn.x - ax0) < kTol && std::fabs(at[2].center().y - at[0].center().y) < kTol);
  CHECK(std::fabs(at[2].size().y - kRow) < kTol && std::fabs(at[2].size().x - 15) < kTol);  // packed anew, along Y
}

// The live preview puts its ghosts where Apply then puts the copies.
TEST(copy_preview_offsets_match_the_copies) {
  constexpr double kPlatX = 218.88, kPlatY = 122.88, kTol = 1e-6;
  for (int fill = 0; fill < 2; ++fill) {
    Scene s;
    addBox(s, 20);
    s.translateSelected({7, -3, 0});  // off centre, so the fill's centring shows
    const rs::Vec3 c0 = s.at(0).box.center();
    const std::vector<rs::Vec3> offs =
        fill ? s.fillOffsets(kPlatX, kPlatY, 2, 5, 10, 5, 20) : s.copyArrayOffsets(4, 3, 1.5, 2.5, 9);
    CHECK(offs.size() == (fill ? 21u : 9u));
    const int made = fill ? s.fillPlatform(kPlatX, kPlatY, 2, 5, 10, 5, 20) : s.copyArray(4, 3, 1.5, 2.5, 9);
    CHECK(made == (fill ? 20 : 9));
    // the array leaves the original where it was: its copies follow it in the scene, the cells in order
    const int first = fill ? 0 : 1;
    CHECK(s.count() == static_cast<int>(offs.size()) + first);
    for (size_t k = 0; k < offs.size(); ++k) {
      const rs::Vec3 got = s.at(static_cast<int>(k) + first).box.center();
      CHECK(std::fabs(got.x - (c0.x + offs[k].x)) < kTol && std::fabs(got.y - (c0.y + offs[k].y)) < kTol);
    }
  }
  Scene e;
  CHECK(e.copyArrayOffsets(2, 2, 1, 1, 3).empty() && e.fillOffsets(kPlatX, kPlatY, 2, 5).empty());  // nothing selected
}

TEST(hide_show_mirror_drop) {
  Scene s;
  addBox(s);
  addBox(s);
  s.setSelection({1});
  s.setSelectedVisible(false);
  CHECK(!s.at(1).visible && s.at(0).visible);
  CHECK(!s.selectionBox().valid());  // hidden models do not count
  s.showAll();
  CHECK(s.at(1).visible);

  s.mirrorSelected();
  CHECK(s.at(1).pl.scale.x < 0 && s.at(1).world().volume() > 0);

  s.translateSelected({0, 0, 9});
  s.dropSelectedToPlatform();
  CHECK(s.at(1).lift == 0 && std::fabs(s.at(1).box.mn.z) < 1e-9);
}

TEST(plates_keep_their_own_models) {
  Scene s;
  CHECK(s.plateCount() == 1 && s.currentPlate() == 0 && s.plateName(0) == QString::fromUtf8("Стол 1"));
  addBox(s);
  addBox(s);
  s.translateSelected({30, 0, 0});

  CHECK(s.addPlate() == 1);
  CHECK(s.plateCount() == 2 && s.currentPlate() == 1 && s.count() == 0 && s.plateName(1) == QString::fromUtf8("Стол 2"));
  CHECK(s.plateModelCount(0) == 2 && s.plateModelCount(1) == 0);
  addBox(s, 10);
  CHECK(s.plateModelNames(1).size() == 1);

  s.setCurrentPlate(0);  // the models come back exactly where they were
  CHECK(s.count() == 2 && std::fabs(s.at(1).box.center().x - 30) < 1e-9);
  CHECK(std::fabs(s.plateWorld(1).volume() - 1000) < 1e-6);  // another plate is sliced from its own models
  CHECK(std::fabs(s.plateWorld(0).volume() - 2 * 8000) < 1e-6);

  s.setSelection({1});
  s.moveSelectedToPlate(1);  // keeps the place on the plate
  CHECK(s.count() == 1 && s.plateModelCount(1) == 2 && s.currentPlate() == 0);
  s.setCurrentPlate(1);
  CHECK(s.count() == 2 && std::fabs(s.at(1).box.center().x - 30) < 1e-9 && !s.at(1).selected);

  // one history for all plates: undoing a change made on another plate switches back to it
  s.setCurrentPlate(0);
  s.addPlate();
  CHECK(s.plateCount() == 3);
  s.undo();  // the third plate
  CHECK(s.plateCount() == 2 && s.currentPlate() == 0);
  s.undo();  // the move
  CHECK(s.currentPlate() == 0 && s.count() == 2 && s.plateModelCount(1) == 1);
  s.redo();
  CHECK(s.count() == 1 && s.plateModelCount(1) == 2);

  // dropped on another plate with a shift: the place on the new plate is shifted too
  s.selectAll();
  s.moveSelectedToPlate(1, -30, 12);
  const std::vector<Scene::PlacedModel> on1 = s.plateModels(1);
  CHECK(on1.size() == 3 && std::fabs(on1[2].pl.position.x + 30) < 1e-9 && std::fabs(on1[2].pl.position.y - 12) < 1e-9);
  CHECK(s.count() == 0 && s.plateModels(0).empty());
}

TEST(removing_plates) {
  Scene s;
  addBox(s);
  s.addPlate();
  addBox(s);
  addBox(s);
  s.addPlate();
  CHECK(s.plateName(2) == QString::fromUtf8("Стол 3"));
  s.removePlate(1);  // not the current one
  CHECK(s.plateCount() == 2 && s.currentPlate() == 1 && s.plateName(1) == QString::fromUtf8("Стол 3"));
  CHECK(s.plateModelCount(0) == 1);
  CHECK(s.addPlate() == 2 && s.plateName(2) == QString::fromUtf8("Стол 2"));  // the free number is reused
  s.removePlate(2);  // the current one: the plate to its left becomes current
  CHECK(s.plateCount() == 2 && s.currentPlate() == 1);
  s.removePlate(0);
  CHECK(s.plateCount() == 1 && s.currentPlate() == 0 && s.count() == 0);
  s.removePlate(0);  // the last plate is only emptied
  CHECK(s.plateCount() == 1);
  s.undo();
  CHECK(s.plateCount() == 2 && s.plateModelCount(0) == 1);

  s.clearAll();  // a new project
  CHECK(s.plateCount() == 1 && s.count() == 0 && s.plateName(0) == QString::fromUtf8("Стол 1"));
  s.undo();
  CHECK(s.plateCount() == 2);
}

TEST(raft_comes_last_in_the_view_mesh) {
  Scene s;
  const int i = addBox(s, 10);
  s.pushUndo();
  s.at(i).lift = 5;
  s.touch(i);
  const rs::SupportCatalog cat = rs::defaultSupportCatalog();
  SupportSet set;
  set.supports = rs::autoSupport(s.at(i).world(), *cat.preset("asp0"), cat, 0.05, &set.report);
  set.mesh = supportSetMesh(set);
  CHECK(!set.supports.empty());
  const size_t bare = set.viewMesh()->t.size();
  CHECK(bare > 0 && set.viewRaftFrom() == bare);  // no raft: nothing to leave out

  const rs::Box b = s.at(i).box;
  set.raft = true;
  set.footprint = {{b.mn.x, b.mn.y}, {b.mx.x, b.mn.y}, {b.mx.x, b.mx.y}, {b.mn.x, b.mx.y}};
  set.mesh = supportSetMesh(set);  // a new mesh: the screen one is made anew, the raft after the supports
  CHECK(set.viewMesh()->t.size() > bare && set.viewRaftFrom() == bare);

  SupportSet::view = SupportSet::ViewNoRaft;  // shown without it: there is none to leave out
  CHECK(set.viewRaftFrom() == set.viewMesh()->t.size() && set.viewMesh()->t.size() == bare);
  SupportSet::view = SupportSet::ViewAll;
}

TEST(supports_follow_their_model) {
  Scene s;
  const int i = addBox(s, 10);
  s.pushUndo();
  s.at(i).lift = 5;
  s.touch(i);
  const rs::SupportCatalog cat = rs::defaultSupportCatalog();
  auto set = std::make_shared<SupportSet>();
  set->supports = rs::autoSupport(s.at(i).world(), *cat.preset("asp0"), cat, 0.05, &set->report);
  set->mesh = std::make_shared<rs::Mesh>(rs::supportMesh(set->supports));
  set->rotationDeg = s.at(i).pl.rotationDeg;
  set->scale = s.at(i).pl.scale;
  set->lift = s.at(i).lift;
  set->x = s.at(i).pl.position.x;
  set->y = s.at(i).pl.position.y;
  CHECK(!set->supports.empty());
  s.pushUndo();
  s.setSupports(i, set);
  const size_t modelTris = s.at(i).world().t.size();
  CHECK(s.combinedWorld().t.size() == modelTris + set->mesh->t.size());
  CHECK(std::fabs(s.combinedWorld().bounds().mn.z) < 1e-9);  // the bases stand on the plate

  // moving the model over the plate carries the supports along
  s.select(i);
  s.translateSelected({7, -3, 0});
  CHECK(s.at(i).supports);
  const rs::Box sb = s.supportWorld(i).bounds(), mb = set->mesh->bounds();
  CHECK(std::fabs(sb.mn.x - mb.mn.x - 7) < 1e-9 && std::fabs(sb.mn.y - mb.mn.y + 3) < 1e-9);
  CHECK(s.plateModels(0)[0].supports == set->viewMesh() && std::fabs(s.plateModels(0)[0].supportShift.x - 7) < 1e-9);

  // a turn carries them along: as many, the tips where they were on the model, the feet on the plate; undo gives
  // back the ones from before
  const size_t many = set->supports.size();
  s.rotateSelected(rs::Mat3::rotationZ(30), s.selectionBox().center());
  CHECK(s.at(i).supports && s.at(i).supports->supports.size() == many);
  CHECK(std::fabs(s.supportWorld(i).bounds().mn.z) < 1e-9);
  CHECK(s.undo() && s.at(i).supports == set);
  CHECK(s.clearSupports({i}) == 1 && !s.at(i).supports);
  CHECK(s.undo() && s.at(i).supports);

  // other plates keep them and slice them too
  s.addPlate();
  CHECK(s.plateWorld(0).t.size() == modelTris + set->mesh->t.size());
}

TEST(fill_platform_centres_on_the_usable_area) {
  Scene s;
  addBox(s, 20);
  CHECK(s.fillPlatform(100, 60, 2, 0, 15, -4) > 0);
  const rs::Box b = s.selectionBox();
  CHECK(std::fabs(b.center().x - 15) < 1e-9 && std::fabs(b.center().y + 4) < 1e-9);
}

TEST(overlap_guard_follows_silhouettes) {
  Scene s;
  // an L: a 40 x 10 foot and a 10 x 30 stem, its bounding box 40 x 40 with an empty corner
  rs::Mesh l = rs::Mesh::makeBox(40, 10, 5);
  l.translate({20, 5, 0});
  rs::Mesh stem = rs::Mesh::makeBox(10, 30, 5);
  stem.translate({5, 25, 0});
  l.append(stem);
  const int a = s.add("L", l);
  const int b = addBox(s, 10);
  s.at(a).pl.position = {0, 0, 0};  // the foot: y -20..-10; the stem: x -20..-10; x > -10, y > -10 is empty
  s.touch(a);
  s.at(b).pl.position = {60, 10, 0};  // the box: x 55..65, y 5..15
  s.touch(b);
  s.select(b);
  const OverlapGuard g = s.overlapGuard();
  CHECK(!g.hits(0, 0));
  CHECK(g.hits(-60, -30));  // onto the foot
  CHECK(g.hits(-75, 0));    // onto the stem
  CHECK(!g.hits(-50, 0));   // inside the bounding box of the L, in its empty corner
  CHECK(!g.hits(-55, -10));
  CHECK(g.hits(-55, -20));  // from the corner down onto the foot
  // nothing else on the plate: never in the way
  s.setSelection({a, b});
  CHECK(!s.overlapGuard().hits(-60, -30));
  // hidden models don't count
  s.select(b);
  s.at(a).visible = false;
  s.touch(a);
  CHECK(!s.overlapGuard().hits(-60, -30));
}

// A model of many triangles is marked by several workers: the guard must be the same as with one.
TEST(overlap_guard_of_a_big_mesh) {
  Scene s;
  rs::Mesh tiles;  // 100 x 100 boxes of 0.4 mm side by side: 40 x 40 mm, 120000 triangles
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 100; ++x) {
      rs::Mesh b = rs::Mesh::makeBox(0.4, 0.4, 1);
      b.translate({x * 0.4 + 0.2, y * 0.4 + 0.2, 0});
      tiles.append(b);
    }
  const int a = s.add("tiles", tiles);
  const int b = addBox(s, 10);
  s.at(a).pl.position = {0, 0, 0};
  s.touch(a);
  s.at(b).pl.position = {60, 0, 0};
  s.touch(b);
  s.select(b);
  const OverlapGuard g = s.overlapGuard();
  CHECK(!g.hits(0, 0));
  CHECK(g.hits(-60, 0));
  CHECK(g.hits(-80, 18));
  CHECK(!g.hits(-60, 30));
}

TEST(supports_by_hand) {
  Scene s;
  const int i = addBox(s, 10);
  s.at(i).lift = 5;
  s.touch(i);
  const rs::SupportCatalog cat = rs::defaultSupportCatalog();
  rs::SupportPoint pt;
  pt.p = {1, 1, 5};
  pt.n = {0, 0, -1};
  pt.kind = rs::SupportKind::Manual;
  pt.size = *cat.size("spl1");
  rs::Support sup;
  CHECK(rs::buildSupport(s.at(i).world(), pt, *cat.preset("asp0"), sup));
  CHECK(sup.base.z == 0 && !sup.onModel);
  s.addSupport(i, sup);
  CHECK(s.at(i).supports && s.at(i).supports->supports.size() == 1);
  CHECK(s.at(i).supports->report.made[static_cast<size_t>(rs::SupportKind::Manual)] == 1);

  // added after a move: stored in the coordinates of the set, drawn where it was clicked
  s.select(i);
  s.translateSelected({4, 0, 0});
  pt.p = {5 + 2, 0, 5};
  CHECK(rs::buildSupport(s.at(i).world(), pt, *cat.preset("asp0"), sup));
  s.addSupport(i, sup);
  CHECK(s.at(i).supports->supports.size() == 2);
  CHECK(std::fabs(s.at(i).supports->supports[1].tip.x - 3) < 1e-9);  // 7 now, 3 in the set
  const double right = s.supportWorld(i).bounds().mx.x - 7;  // base disc of 5.5 mm (a 10-gon) around x = 7
  CHECK(right > 2.6 && right < 2.76);

  // at another height they follow the model (the foot stays on the plate), and back at the old one they are as they were
  const std::shared_ptr<const SupportSet> before = s.at(i).supports;
  const double tipZ = s.supportsWorld(i)[0].tip.z;
  s.translateSelected({0, 0, -2});
  CHECK(s.at(i).supports && s.at(i).supports != before);
  CHECK(std::fabs(s.supportsWorld(i)[0].tip.z - (tipZ - 2)) < 1e-9 && s.supportsWorld(i)[0].base.z == 0);
  s.translateSelected({0, 0, 2});
  CHECK(s.at(i).supports == before);

  s.setSupportList(i, {s.supportsWorld(i)[1]});
  CHECK(s.at(i).supports->supports.size() == 1 && s.at(i).supports->report.pillars == 1);
  CHECK(s.undo() && s.at(i).supports->supports.size() == 2);
  s.setSupportList(i, {});
  CHECK(!s.at(i).supports);

  // a point on the plate side of nothing: no floor and nothing below to stand on
  pt.p = {0, 0, 5};
  rs::AutoSupportPreset ground = *cat.preset("asp0");
  ground.onlyOnGround = true;
  rs::Mesh shelf = rs::Mesh::makeBox(40, 40, 2);
  rs::Mesh roof = rs::Mesh::makeBox(10, 10, 2);
  roof.translate({0, 0, 5});
  shelf.append(roof);
  CHECK(!rs::buildSupport(shelf, pt, ground, sup));
}

// Picked supports are moved, resized and deleted by replacing the model's list: world coordinates in and out, the
// counters follow, one undo step.
TEST(support_list_is_replaced_in_world_coordinates) {
  Scene s;
  const int i = addBox(s, 10);
  s.at(i).lift = 5;
  s.touch(i);
  const rs::SupportCatalog cat = rs::defaultSupportCatalog();
  rs::SupportPoint pt;
  pt.n = {0, 0, -1};
  pt.kind = rs::SupportKind::Manual;
  pt.size = *cat.size("spl1");
  std::vector<rs::Support> list;
  for (double x : {-2.0, 0.0, 2.0}) {
    pt.p = {x, 0, 5};
    rs::Support sup;
    CHECK(rs::buildSupport(s.at(i).world(), pt, *cat.preset("asp0"), sup));
    list.push_back(sup);
  }
  s.setSupportList(i, list);
  CHECK(s.at(i).supports && s.at(i).supports->supports.size() == 3);
  CHECK(s.at(i).supports->report.made[static_cast<size_t>(rs::SupportKind::Manual)] == 3);

  // after a move of the model, the list comes out where the supports are now
  s.select(i);
  s.translateSelected({4, 0, 0});
  std::vector<rs::Support> now = s.supportsWorld(i);
  CHECK(now.size() == 3 && std::fabs(now[1].tip.x - 4) < 1e-9);

  // move the middle one, drop the last: one step back brings all three
  pt.p = {7, 3, 5};
  rs::Support moved;
  CHECK(rs::buildSupport(s.at(i).world(), pt, *cat.preset("asp0"), moved));
  now[1] = moved;
  now.pop_back();
  s.setSupportList(i, now);
  const std::vector<rs::Support> after = s.supportsWorld(i);
  CHECK(after.size() == 2 && std::fabs(after[1].tip.x - 7) < 1e-9 && std::fabs(after[1].tip.y - 3) < 1e-9);
  CHECK(s.at(i).supports->report.made[static_cast<size_t>(rs::SupportKind::Manual)] == 2);
  CHECK(s.undo() && s.supportsWorld(i).size() == 3);
  s.setSupportList(i, {});
  CHECK(!s.at(i).supports);
}

// Braces and a raft belong to the supports of a model: they go with it, come back with undo, are kept in a project.
TEST(braces_and_raft_follow_the_supports) {
  Scene s;
  const int i = addBox(s, 10);
  s.at(i).lift = 20;
  s.touch(i);
  const rs::SupportCatalog cat = rs::defaultSupportCatalog();
  for (double x : {-3.0, 3.0}) {
    rs::SupportPoint pt;
    pt.p = {x, 0, 20};
    pt.n = {0, 0, -1};
    pt.kind = rs::SupportKind::Manual;
    pt.size = *cat.size("spl1");
    rs::Support sup;
    CHECK(rs::buildSupport(s.at(i).world(), pt, *cat.preset("asp0"), sup));
    s.addSupport(i, sup);
  }
  auto bars = [&] {
    int n = 0;
    for (const rs::Support& x : s.supportsWorld(i)) n += x.brace;
    return n;
  };
  CHECK(bars() == 0);
  const int made = s.addBraces({i}, rs::BraceOptions{});
  CHECK(made > 0 && bars() == made && s.at(i).supports->supports.size() == 2 + static_cast<size_t>(made));
  CHECK(s.at(i).supports->report.total() == 2);  // bars are not supports of their own
  // asking again replaces them rather than doubling them
  CHECK(s.addBraces({i}, rs::BraceOptions{}) == made && bars() == made);
  CHECK(s.undo() && bars() == made);
  CHECK(s.removeBraces({i}) == made && bars() == 0);
  CHECK(s.undo() && bars() == made);
  // between two picked supports (Alt on both) the bars are made anew too, not put on top of the ones there
  CHECK(s.addBraces({i}, rs::BraceOptions{}, {{i, 0}, {i, 1}}) == made && bars() == made);

  // a raft: its mesh is in the supports' mesh, on the plate, wider than the bases by the margin
  QString why;
  const double before = s.supportWorld(i).bounds().mx.x;
  CHECK(!s.setRaft(i, true, 25, 3, &why) && !why.isEmpty());  // the model stands at 20: a 25 mm raft is not possible
  CHECK(!s.at(i).supports->raft);
  CHECK(s.setRaft(i, true, 1.0, 3.0, &why));
  const rs::Box raft = s.supportWorld(i).bounds();
  CHECK(s.at(i).supports->raft && std::fabs(raft.mn.z) < 1e-9);
  CHECK(raft.mx.x > before + 2 && raft.mx.x < 3 + 2.75 + 3 + 0.5 + 1e-9);
  CHECK(s.undo() && !s.at(i).supports->raft && std::fabs(s.supportWorld(i).bounds().mx.x - before) < 1e-9);
  CHECK(s.redo() && s.at(i).supports->raft);

  // it moves with the model, and survives what is done to the supports
  s.select(i);
  s.translateSelected({4, 0, 0});
  CHECK(std::fabs(s.supportWorld(i).bounds().mx.x - (raft.mx.x + 4)) < 1e-9);
  s.removeBraces({i});
  CHECK(std::fabs(s.supportWorld(i).bounds().mx.x - (raft.mx.x + 4)) < 1e-9);
  std::vector<rs::Support> all = s.supportsWorld(i);
  all.pop_back();
  s.setSupportList(i, all);  // one support less: the raft is drawn again from what is left
  // the base of the one at x = 3 reached 8.75 + 4; now the outline of the model (up to 4 + 5) and the margin set it
  CHECK(s.at(i).supports->raft && s.supportWorld(i).bounds().mx.x < raft.mx.x + 4 - 0.5);
  CHECK(std::fabs(s.supportWorld(i).bounds().mx.x - (4 + 5 + 3)) < 0.1);

  // a project keeps it
  const QString path = QDir(QDir::tempPath()).filePath("rs_scene_test_raft.rsproj");
  QString err;
  CHECK(s.saveProject(path, {}, &err));
  Scene r;
  CHECK(r.loadProject(path, nullptr, &err));
  CHECK(r.at(0).supports && r.at(0).supports->raft && r.at(0).supports->raftThickness == 1.0 &&
        r.at(0).supports->raftMargin == 3.0 && !r.at(0).supports->footprint.empty());
  CHECK(std::fabs(r.supportWorld(0).volume() - s.supportWorld(i).volume()) < 1e-6);
  QFile::remove(path);

  // no supports: no raft
  Scene t;
  const int j = addBox(t, 10);
  t.at(j).lift = 20;
  t.touch(j);
  CHECK(!t.setRaft(j, true, 1, 3, &why) && t.setRaft(j, false, 1, 3));
}

// The ends of a measurement stay on their points of the model when it moves, turns or is scaled; a floor point stays;
// an end whose model is gone says so.
TEST(measurement_ends_follow_their_models) {
  Scene s;
  const int i = addBox(s, 10);  // 10 mm cube, its footprint centred on the origin
  const rs::Vec3 top{2, 1, 10}, corner{-5, -5, 0};
  MeasureEnd a = s.anchorEnd(i, top), b = s.anchorEnd(i, corner), floor = s.anchorEnd(-1, {30, 40, 0});
  rs::Vec3 w;
  CHECK(a.model == i && a.base && floor.model == -1);
  CHECK(s.endPosition(a, w) && dist(w, top) < 1e-9);
  CHECK(s.endPosition(floor, w) && dist(w, {30, 40, 0}) < 1e-9);

  s.select(i);
  s.translateSelected({5, 0, 0});
  CHECK(s.endPosition(a, w) && dist(w, {7, 1, 10}) < 1e-9);
  CHECK(s.endPosition(floor, w) && dist(w, {30, 40, 0}) < 1e-9);

  // a quarter turn about the model's own vertical: (2, 1) round (5, 0) is (-1, 2) from it
  s.rotateSelected(rs::Mat3::rotationZ(90), {5, 0, 0});
  CHECK(s.endPosition(a, w) && dist(w, {4, 2, 10}) < 1e-9);

  // twice as big: the distance between two ends on the model doubles
  rs::Vec3 wa, wb;
  CHECK(s.endPosition(a, wa) && s.endPosition(b, wb));
  const double before = rs::length(wa - wb);
  s.scaleSelected({2, 2, 2}, {5, 0, 0});
  CHECK(s.endPosition(a, wa) && s.endPosition(b, wb) && std::fabs(rs::length(wa - wb) - 2 * before) < 1e-9);

  // another mesh in its place (repair, hollowing) or no model at all: the end is gone
  Scene t;
  const int k = addBox(t, 10);
  const MeasureEnd e = t.anchorEnd(k, {0, 0, 10});
  CHECK(t.endPosition(e, w));
  t.setBase(k, std::make_shared<rs::Mesh>(*t.at(k).base));
  CHECK(!t.endPosition(e, w));
  const MeasureEnd e2 = t.anchorEnd(k, {0, 0, 10});
  t.clear();
  CHECK(!t.endPosition(e2, w));
}

TEST(hollowing_is_undone_and_copied_with_the_model) {
  Scene s;
  addBox(s);
  const auto solid = s.at(0).base;
  rs::HollowOptions o;
  rs::Mesh hollow = *solid;
  hollow.append(rs::hollowShell(*solid, o));
  s.pushUndo();
  s.setBase(0, std::make_shared<rs::Mesh>(hollow), solid, o.wall);
  CHECK(s.at(0).world().volume() < 8000 * 0.8);
  CHECK(s.at(0).solid == solid && s.at(0).wall == 2.0);
  const int copy = s.duplicate(0);
  CHECK(s.at(copy).base == s.at(0).base && s.at(copy).solid == solid);
  s.undo();
  s.undo();
  CHECK(s.count() == 1 && s.at(0).base == solid && !s.at(0).solid);
  CHECK(std::fabs(s.at(0).world().volume() - 8000) < 1e-6);
}

TEST(holes_stay_on_their_model) {
  Scene s;
  addBox(s);  // 20 x 20 x 20, centred, on the plate
  s.at(0).pl.position.x = 30;
  s.touch(0);
  s.addHole(0, {35, 0, 20}, {0, 0, -1}, 2, 5);
  CHECK(s.at(0).holes.size() == 1 && s.at(0).holeMesh);
  CHECK(dist(s.holeCenterWorld(0, 0), {35, 0, 20}) < 1e-9);

  s.select(0);
  s.translateSelected({-10, 5, 0});
  CHECK(dist(s.holeCenterWorld(0, 0), {25, 5, 20}) < 1e-9);
  const rs::Box cut = s.combinedCuts().bounds();
  CHECK(std::fabs(cut.center().x - 25) < 1e-9 && std::fabs(cut.mn.z - 15) < 1e-9);

  // it turns with the model: a quarter turn about X takes the top to the side
  s.rotateSelected(rs::Mat3::rotationX(90), s.at(0).box.center());
  const rs::Vec3 axis = s.combinedCuts().bounds().size();
  CHECK(axis.y > axis.z);  // the cylinder now lies along Y

  // a model scaled twice as large gets the size asked for, in mm
  Scene big;
  addBox(big);
  big.at(0).pl.scale = {2, 2, 2};
  big.touch(0);
  big.addHole(0, {0, 0, 40}, {0, 0, -1}, 3, 5);
  const rs::Vec3 size = big.combinedCuts().bounds().size();
  CHECK(std::fabs(size.x - 6) < 0.05 && std::fabs(size.y - 6) < 0.05);

  CHECK(s.undo());  // the turn
  CHECK(s.at(0).holes.size() == 1);
  s.removeHole(0, 0);
  CHECK(s.at(0).holes.empty() && !s.at(0).holeMesh && s.combinedCuts().empty());
  s.undo();
  CHECK(s.at(0).holes.size() == 1);
  CHECK(s.clearHoles({0}) == 1);
  CHECK(s.at(0).holes.empty());
  CHECK(s.clearHoles({0}) == 0);
}

TEST(hidden_models_have_no_cuts_and_other_plates_keep_theirs) {
  Scene s;
  addBox(s);
  s.addHole(0, {0, 0, 20}, {0, 0, -1}, 2, 5);
  s.select(0);
  s.setSelectedVisible(false);
  CHECK(s.combinedCuts().empty());
  s.showAll();
  CHECK(!s.combinedCuts().empty());
  s.addPlate();
  CHECK(s.combinedCuts().empty());
  CHECK(!s.plateCuts(0).empty());
}

TEST(project_file_brings_everything_back) {
  const QString path = QDir(QDir::tempPath()).filePath("rs_scene_test_project.rsproj");
  Scene s;
  addBox(s);
  addBox(s, 10);
  s.at(1).pl.position = {25, -5, 0};
  s.at(1).pl.rotationDeg = {0, 0, 30};
  s.at(1).pl.scale = {1.5, 1.5, 1.5};
  s.at(1).lift = 3;
  s.touch(1);
  s.select(0);
  const int copy = s.duplicate(0);  // shares the mesh of model 0
  rs::Mesh hollow = *s.at(0).base;
  rs::HollowOptions o;
  hollow.append(rs::hollowShell(*s.at(0).base, o));
  const auto solid = s.at(0).base;
  s.setBase(0, std::make_shared<rs::Mesh>(hollow), solid, o.wall);
  s.setBase(copy, s.at(0).base, solid, o.wall);
  s.addHole(0, {0, 0, 20}, {0, 0, -1}, 2, 5);
  rs::Support sup;
  sup.tip = {1, 2, 3};
  sup.tipJoin = {1, 2, 2};
  sup.knee = {1, 2, 2};
  sup.base = {1, 2, 0};
  s.addSupport(1, sup);
  s.addPlate();
  addBox(s, 5);
  s.setCurrentPlate(0);
  s.select(1);

  const QJsonObject extra{{"printer", "test-printer"}};
  QString err;
  CHECK(s.saveProject(path, extra, &err));

  Scene r;
  addBox(r);  // whatever was on the plate goes
  QJsonObject back;
  CHECK(r.loadProject(path, &back, &err));
  CHECK(back["printer"].toString() == "test-printer");
  CHECK(!r.canUndo() && !r.canRedo());
  CHECK(r.plateCount() == 2 && r.currentPlate() == 0 && r.count() == 3 && r.plateModelCount(1) == 1);
  CHECK(r.selectedCount() == 1 && r.selected() == 1);
  CHECK(r.at(0).name == s.at(0).name && r.at(0).fileName == s.at(0).fileName);
  CHECK(r.at(0).base == r.at(copy).base);  // copies share their mesh again
  CHECK(r.at(0).solid == r.at(copy).solid && r.at(0).solid && r.at(0).wall == 2.0);
  CHECK(r.at(0).base->t.size() == s.at(0).base->t.size());
  CHECK(std::fabs(r.at(0).world().volume() - s.at(0).world().volume()) < 1e-6);
  CHECK(r.at(0).holes.size() == 1 && r.at(0).holeMesh);
  CHECK(dist(r.holeCenterWorld(0, 0), s.holeCenterWorld(0, 0)) < 1e-9);
  CHECK(r.at(1).lift == 3 && r.at(1).pl.rotationDeg.z == 30 && r.at(1).pl.scale.x == 1.5);
  CHECK(dist(r.at(1).box.mn, s.at(1).box.mn) < 1e-9);
  CHECK(r.at(1).supports && r.at(1).supports->supports.size() == 1 && r.at(1).supports->mesh);
  CHECK(dist(r.at(1).supports->supports[0].tip, sup.tip) < 1e-9);
  CHECK(r.plateCuts(1).empty() && r.plateModelNames(1).size() == 1);

  // what cannot be read leaves the scene alone
  QFile bad(path);
  CHECK(bad.open(QIODevice::WriteOnly));
  bad.write("this is not a project");
  bad.close();
  CHECK(!r.loadProject(path, &back, &err) && !err.isEmpty());
  CHECK(r.count() == 3);
  QFile::remove(path);
  CHECK(!r.loadProject(path, &back, &err));
}

TEST(mirror_images_follow_the_axes_of_the_model) {
  Scene s;
  const int i = s.add("m", rs::Mesh::makeBox(40, 20, 10));
  s.at(i).pl.position.x = 5;
  s.at(i).lift = 6;
  s.touch(i);
  CHECK(s.mirrorImages(i, {15, 4, 6}, false, false).empty());
  const auto four = s.mirrorImages(i, {15, 4, 6}, true, true);
  CHECK(four.size() == 3);
  if (four.size() != 3) return;
  CHECK(dist(four[0], {-5, 4, 6}) < 1e-9 && dist(four[1], {15, -4, 6}) < 1e-9 && dist(four[2], {-5, -4, 6}) < 1e-9);
  // turned on the plate: across the middle of the model as it stands, not across the world's X
  s.at(i).pl.rotationDeg = {0, 0, 30};
  s.touch(i);
  const auto point = [&](double x, double y, double z) { return rs::placePoint(s.at(i).pl, {x, y, z}); };
  CHECK(dist(s.mirrorImages(i, point(10, 4, 0), true, false)[0], point(-10, 4, 0)) < 1e-9);
  CHECK(dist(s.mirrorImages(i, point(10, 4, 0), false, true)[0], point(10, -4, 0)) < 1e-9);
  // stood on its side: its own Z now runs along X (the mesh is 0..10 high)
  s.at(i).pl.rotationDeg = {0, 90, 0};
  s.touch(i);
  CHECK(dist(s.mirrorImages(i, point(3, 4, 2), true, false)[0], point(3, 4, 8)) < 1e-9);
}

TEST(only_models_that_hang_in_the_air_are_floating) {
  Scene s;
  const auto put = [&s](double x, double lift) {
    const int i = addBox(s, 10);
    s.at(i).pl.position.x = x;
    s.at(i).lift = lift;
    s.touch(i);
    return i;
  };
  const int supported = put(0, 5);
  put(0, 15);               // stands on the supported one
  put(40, 0);               // on the platform
  put(40, 20);              // held by the next one only
  put(40, 10);
  const int loose = put(80, 5);
  CHECK(s.floating().size() == 3);  // the supported pair has no supports yet
  rs::Support sup;
  sup.tip = {0, 0, 5};
  sup.tipJoin = sup.knee = {0, 0, 4};
  sup.base = {0, 0, 0};
  s.addSupport(supported, sup);
  CHECK(s.floating() == std::vector<int>{loose});
  s.at(loose).visible = false;
  CHECK(s.floating().empty());
}

TEST(importing_a_project_keeps_what_is_open) {
  const QString path = QDir::temp().filePath("rs_import_test.rsproj");
  Scene s;  // two models on one plate, a third on another
  s.at(addBox(s)).pl.position.x = -15;
  s.touch(0);
  s.at(addBox(s)).pl.position.x = 15;
  s.touch(1);
  rs::Support sup;
  sup.tip = {15, 0, 3};
  sup.tipJoin = sup.knee = {15, 0, 2};
  sup.base = {15, 0, 0};
  s.addSupport(1, sup);
  s.addPlate();
  addBox(s, 5);
  s.setCurrentPlate(0);
  QString err;
  CHECK(s.saveProject(path, {}, &err));
  const auto data = Scene::readProject(path, &err);
  QFile::remove(path);
  CHECK(data);
  if (!data) return;

  rs::PrinterProfile printer;
  Scene r;
  addBox(r);
  const rs::Box before = r.at(0).box;
  CHECK(r.importProject(*data, printer, 5));
  CHECK(r.count() == 3 && r.plateCount() == 2 && r.plateModelCount(1) == 1 && r.plateName(1) != r.plateName(0));
  CHECK(dist(r.at(0).box.mn, before.mn) < 1e-9 && !r.at(0).selected && r.selectedCount() == 2);
  CHECK(std::fabs(r.at(1).box.mn.x - before.mx.x - 5) < 1e-6);  // beside it, and as they stood to each other
  CHECK(std::fabs(r.at(2).pl.position.x - r.at(1).pl.position.x - 30) < 1e-9);
  CHECK(std::fabs(r.supportsWorld(2)[0].tip.x - r.at(2).pl.position.x) < 1e-9);  // the supports go along
  CHECK(r.undo() && r.count() == 1 && r.plateCount() == 1);

  r.at(0).pl.position.x = 60;  // nothing in the way: the models stay where the project has them
  r.touch(0);
  CHECK(r.importProject(*data, printer, 5) && r.at(1).pl.position.x == -15);
}

TEST(load_groups_count_copies_only) {
  const auto all = [](const ModelItem&) { return true; };
  Scene s;
  addBox(s);
  const int copy = s.duplicate(0);
  CHECK(sameCopy(s.at(0), s.at(copy)));
  std::vector<LoadGroup> g = loadGroups(s, all);
  CHECK(g.size() == 1 && g[0].count == 2);

  addBox(s);  // another model with the same box and triangle count: not a copy
  CHECK(!sameCopy(s.at(0), s.at(2)));
  g = loadGroups(s, all);
  CHECK(g.size() == 2 && g[0].count + g[1].count == 3);

  s.select(copy);  // turned copy: its own layers
  s.rotateSelected(rs::Mat3::rotationZ(45), s.at(copy).box.center());
  CHECK(!sameCopy(s.at(0), s.at(copy)));
  g = loadGroups(s, all);
  CHECK(g.size() == 3);
  CHECK(loadGroups(s, [](const ModelItem& m) { return m.selected; }).size() == 1);

  // copies are counted: two cubes of one shape have twice the area of one
  Scene one;
  addBox(one);
  const std::vector<float> a1 = groupAreas(loadGroups(one, all), 0.1, nullptr);
  one.duplicate(0);
  const std::vector<float> a2 = groupAreas(loadGroups(one, all), 0.1, nullptr);
  CHECK(!a1.empty() && a1.size() == a2.size() && std::fabs(a2[0] - 2 * a1[0]) < 1e-3);
}

TEST(model_id_survives_renumbering) {
  Scene s;
  addBox(s);
  addBox(s);
  const std::uint64_t id = s.at(1).id;
  CHECK(id != 0 && s.at(0).id != id);
  CHECK(s.at(s.duplicate(1)).id != id);  // a copy is another model
  s.remove(0);
  CHECK(s.rowOf(id) == 0);
  s.undo();
  CHECK(s.rowOf(id) == 1);  // undo brings back the same models
  s.select(1);
  s.copySelection();
  s.paste();
  CHECK(s.at(s.count() - 1).id != id);
  s.addPlate();
  CHECK(s.rowOf(id) == -1);  // on another plate now
  s.setCurrentPlate(0);
  CHECK(s.rowOf(id) == 1);
}

TEST(undo_history_keeps_to_a_mesh_budget) {
  Scene s;
  addBox(s);
  const rs::Mesh box = rs::Mesh::makeBox(20, 20, 20);
  const size_t one = box.v.size() * sizeof(rs::Vec3) + box.t.size() * sizeof(rs::Tri);
  s.setUndoMeshBudget(one * 2 + one / 2);
  for (int k = 0; k < 10; ++k) {  // each step leaves the old mesh to the history only
    s.pushUndo();
    s.setBase(0, std::make_shared<rs::Mesh>(box));
  }
  int steps = 0;
  while (s.undo()) ++steps;
  CHECK(steps == 4);  // three old meshes go over the budget: the steps before the third are dropped
}

int main() {
  lang::load("ru", RS_DATA_DIR "/lang");  // the checks compare with the Russian texts
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash must not take the name of the test it happened in with it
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

TEST(replaced_model_keeps_its_supports_on_the_new_surface) {
  Scene s;
  const int i = addBox(s, 10);
  s.at(i).lift = 5;
  s.touch(i);
  const rs::SupportCatalog cat = rs::defaultSupportCatalog();
  rs::SupportPoint pt;
  pt.n = {0, 0, -1};
  pt.kind = rs::SupportKind::Manual;
  pt.size = *cat.size("spl1");
  rs::Support sup;
  for (const rs::Vec3& p : {rs::Vec3{1, 1, 5}, rs::Vec3{4, 4, 5}}) {
    pt.p = p;
    CHECK(rs::buildSupport(s.at(i).world(), pt, *cat.preset("asp0"), sup));
    s.addSupport(i, sup);
  }
  const auto oldBase = s.at(i).base;
  const rs::Support kept = s.supportsWorld(i)[0];

  // a narrower box: the support in the middle stays as it was, the one by the edge goes to the new edge
  CHECK(s.replaceMesh(i, rs::Mesh::makeBox(7, 7, 10), "new", "new.stl") == 0);
  std::vector<rs::Support> now = s.supportsWorld(i);
  CHECK(now.size() == 2 && s.at(i).fileName == "new.stl");
  CHECK(rs::length(now[0].tip - kept.tip) < 1e-9 && rs::length(now[0].base - kept.base) < 1e-9);
  CHECK(std::fabs(now[1].tip.x - 3.5) < 1e-6 && std::fabs(now[1].tip.y - 3.5) < 1e-6 && std::fabs(now[1].tip.z - 5) < 1e-6);

  // one undo step brings back the old mesh and supports
  s.undo();
  CHECK(s.at(i).base == oldBase && std::fabs(s.supportsWorld(i)[1].tip.x - 4) < 1e-9);

  // too small: the edge support has no surface within reach and goes
  CHECK(s.replaceMesh(i, rs::Mesh::makeBox(2, 2, 10), "small", "small.stl") == 1);
  CHECK(s.supportsWorld(i).size() == 1);
}

TEST(individual_stl_files_get_unique_names) {
  const QStringList got = uniqueFileStems({"Cube", "cube", "Cube", "a/b:c", "", " dot. ", "Cube_2"});
  CHECK(got == QStringList({"Cube", "cube_2", "Cube_3", "a_b_c", "model", "dot", "Cube_2_2"}));
}

TEST(selected_only_export_mesh) {
  Scene s;
  const int a = s.add("a", rs::Mesh::makeBox(10, 10, 10));
  s.add("b", rs::Mesh::makeBox(10, 10, 10));
  s.select(a);
  CHECK(s.combinedWorld(true).t.size() * 2 == s.combinedWorld().t.size());
}
