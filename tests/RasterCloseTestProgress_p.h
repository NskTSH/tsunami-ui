#pragma once

#include "model/LoadControl.h"

// Test executable supplies this function. Only the private test-variant session
// object calls it; the production session object has no hook or dependency.
void RasterCloseTestProgress(const LoadProgress& progress);
