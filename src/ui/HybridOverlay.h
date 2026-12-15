#pragma once

#include "GridScene.h"

#include <memory>

// Reads a combined MC/DG computation overlay: a JSON description
// (format "nsktsh-hybrid-overlay", version 1) of the raster grid, the lines of
// the decomposition with the method of each, and optionally the native DG mesh
// (nodes in metres, cell-centre registration, y from the southern row) with one
// value per triangle. A bound field can declare mesh.element_value_dataset_id;
// otherwise it corresponds to state_eta_max. Relative file names resolve
// against the JSON's folder.
// Windows share a live, immutable parse when the description and its tables
// have the same contents.
std::shared_ptr<const HybridOverlay> LoadHybridOverlay(const QString& path, QString* error = nullptr);
