// Printer catalog: data-driven profiles. The list of printers is not part of the code: it is read from JSON
// files (the ones shipped in data/printers, plus the user's own), the same schema everywhere.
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
  // Adds the printers of a JSON file ({"printers": [...]}); entries with a known id are replaced.
  bool loadFile(const std::string& path, std::string& err);
  bool loadText(const std::string& json, std::string& err);
  // Loads every *.json file of a folder in name order; a broken file is reported in `err` and skipped.
  bool loadDirectory(const std::string& dir, std::string& err);

  const std::vector<CatalogEntry>& entries() const { return entries_; }
  const CatalogEntry* find(const std::string& id) const;
  // Adds an entry, or replaces the one with the same id.
  void add(const CatalogEntry& e);
  bool remove(const std::string& id);

 private:
  std::vector<CatalogEntry> entries_;
};

}  // namespace rs
