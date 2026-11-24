#pragma once

#include "model/LoadControl.h"

#include <hdf5.h>

namespace Hdf5Support {

// Caller holds Guard. Reads at most 64 KiB of rank-1 U8 or rank-2 IEEE F64
// values. Chunked data is decoded through bounded raw-chunk filters; it never
// enters HDF5's automatically growing DEFLATE decoder.
bool ReadSlice(hid_t dataset, hid_t nativeType, int rank,
               const hsize_t* start, const hsize_t* count, void* output,
               const LoadControl& control = {});

} // namespace Hdf5Support
