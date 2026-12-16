// Lychee Slicer projects (*.lys): the models with their placement and the supports made for them. The layout was
// read from sample files (see README, "Проекты Lychee"); print settings, hollowing and holes of a project are not
// taken.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "rs/mesh.h"
#include "rs/meshtools.h"
#include "rs/supports.h"

namespace rs {

// One support as the project stores it. `tip` and its normal are in the coordinates of the model's mesh. `base` of
// a support on the plate is counted from the model's place, in a frame turned with the model about the vertical; it
// is in mesh coordinates when the support stands on the model or on another support, or is a brace between two.
struct LycheeSupport {
  Vec3 tip, tipNormal;    // contact point, and the direction the tip leaves the model in
  Vec3 base, baseNormal;
  bool onModel = false;   // the base is a lower tip on the model or on another support
  bool brace = false;     // a bar between two supports: from `tip` to `base`
  bool mini = false;      // a short support between two near faces of the model
  double contactD = 0.3, tipD = 0.5, tipLength = 1;
  double breakD = 0;      // the break point of the tip (settings.tip.breakPoint), 0: none
  double baseCone = 1.5;  // height of the cone from the base disc up to the column (`joinCone`)
  double baseD = 5, baseH = 0.35, kneeHeight = 0.5;  // kneeHeight: where a leaning column turns down, above the plate
  double baseTipContactD = 0.3, baseTipD = 0.5, baseTipLength = 1;
};

// A drain hole of a model, in the coordinates of its mesh. The normal leaves the model.
struct LycheeHole {
  Vec3 tip, tipNormal;
  double diameter = 1, depth = 3;
  bool square = false;  // a "cube" hole in Lychee; ours is always round
};

struct LycheeObject {
  std::string name;
  int mesh = -1;       // index into LycheeProject::meshes
  Vec3 position;       // x, y on the plate; z is the height of the lowest point above the plate
  Vec3 rotationDeg;    // about X, then Y, then Z, like rs::Placement
  Vec3 scale{1, 1, 1};
  std::vector<LycheeSupport> supports;
  bool hollow = false;  // hollowing is on: walls of `hollowWall` mm
  double hollowWall = 0;
  std::vector<LycheeHole> holes;
  bool foundation = false;  // Lychee's foundation: a plate under the supports, `foundationSize` mm thick
  double foundationSize = 0;
  std::string foundationType;  // "vectoriel", "pixelateRound", "rectangle", "cube", ...
  double foundationScale = 100;  // percent
};

struct LycheeProject {
  std::vector<Mesh> meshes;           // as stored: centred on their boxes
  std::vector<std::string> meshFiles;
  std::vector<LycheeObject> objects;  // empty when the scene could not be read: then only the meshes are known
  std::string sceneError;             // why, in that case
  std::vector<std::string> skipped;   // names of the objects on the scene whose mesh is not in the file
};

// False with `err` set when the file is not a Lychee project or is damaged (sizes, offsets and indices are checked
// against the file before use). A scene that does not read (another version, another key) is not an error: the
// meshes still come in and `sceneError` says what happened.
bool loadLycheeProject(const std::string& path, LycheeProject& out, std::string& err);
bool parseLycheeProject(const std::vector<uint8_t>& data, LycheeProject& out, std::string& err);

// Lychee's settings backup (*.lyx): its support sizes and auto-support presets, as ours. Light, Medium and Heavy keep
// the ids they have in Lychee and here (spl0..spl2), as do the auto-support presets (asp0 is Default); the user's own
// sizes become "lyx-<their id>". `favorites`: the user's favourite sizes in order; `notRound`: the names of sizes whose
// tip, column or base is not a cone or a cylinder in Lychee (ours are, so these come in round).
struct LycheeSupportSettings {
  std::vector<SupportSize> sizes;
  std::vector<AutoSupportPreset> presets;
  std::vector<std::string> favorites, notRound;
};
bool loadLycheeSettings(const std::string& path, LycheeSupportSettings& out, std::string& err);
bool parseLycheeSettings(const std::vector<uint8_t>& data, LycheeSupportSettings& out, std::string& err);

// The supports of an object in plate coordinates, for a model placed as the object says. A point p of the object's
// mesh stands at R * (scale * p) + shift, R being the object's rotation; `shift` is what the caller's placement of
// the mesh works out to.
std::vector<Support> lycheeSupports(const LycheeObject& object, const Vec3& shift);

// A model of the plate on its way into a Lychee project.
struct LycheeExportModel {
  std::string name;
  std::shared_ptr<const Mesh> mesh;  // copies that share it are stored once
  Placement pl;                      // world = R * (scale * p) + position, position.z included
  std::vector<Support> supports;     // in plate coordinates
  std::vector<DrainHole> holes;      // in the coordinates of `mesh`
  bool raft = false;
  double raftThickness = 1, raftMargin = 3;
  RaftShape raftShape = RaftShape::Hull;
};

// Writes the models with their supports, holes and rafts as a Lychee project. `templatePath` is the shipped
// data/lychee/scene.json: a scene of Lychee 7.6 without models, and an object, a support and a hole of one, which give
// every field we have no value for. `previewPng` is the picture Lychee shows for the file. Not carried over: what
// Lychee has no shape for (the fillet of joined supports, the exact outline of a raft).
bool saveLycheeProject(const std::string& path, const std::string& templatePath, const std::vector<LycheeExportModel>& models,
                       const std::vector<uint8_t>& previewPng, std::string& err);

}  // namespace rs
