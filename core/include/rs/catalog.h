// Printer catalog: data-driven profiles. A built-in list ships with the library; extra files
// (same JSON schema) add new printers or override entries with the same id.
#pragma once

#include <string>
#include <vector>

#include "rs/profile.h"

namespace rs {

struct CatalogEntry {
  PrinterProfile printer;
  PrintProfile print;  // default print settings for this printer
  ResinProfile resin;
};

class Catalog {
 public:
  static Catalog builtIn();

  // Adds the printers of a JSON file ({"printers": [...]}); entries with a known id are replaced.
  bool loadFile(const std::string& path, std::string& err);
  bool loadText(const std::string& json, std::string& err);

  const std::vector<CatalogEntry>& entries() const { return entries_; }
  const CatalogEntry* find(const std::string& id) const;

 private:
  std::vector<CatalogEntry> entries_;
};

// JSON text of the built-in catalog (also a template for user files).
const char* builtInCatalogJson();

}  // namespace rs
