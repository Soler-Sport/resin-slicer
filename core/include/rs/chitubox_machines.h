// Printers described by the machine files of an installed CHITUBOX (machinecfg/<vendor>/<machine>.cfgx, JSON). They
// are read where CHITUBOX keeps them, not copied into this project. A machine becomes a catalog entry when it takes a
// file format we write (CTB v5 or Goo v5.1); the others are only counted.
#pragma once

#include <string>
#include <vector>

#include "rs/catalog.h"

namespace rs {

// One machine file. False when the file is broken (`why` says why) or the machine takes no format we write
// (`unsupported` is set and `why` names its formats).
bool readChituboxMachine(const std::string& text, const std::string& folderVendor, CatalogEntry& out, std::string& why,
                         bool* unsupported = nullptr);

struct ChituboxImport {
  int files = 0, added = 0, known = 0;   // `known`: machines the catalog already has (by machine type)
  std::vector<std::string> unsupported;  // "machine (formats)"
  std::vector<std::string> errors;       // "file: why"
};

// Every machinecfg/<vendor>/*.cfgx under `dir` into `out`; a machine whose type `known` or `out` already has is skipped.
ChituboxImport importChituboxMachines(const std::string& dir, Catalog& out, const Catalog& known);

}  // namespace rs
