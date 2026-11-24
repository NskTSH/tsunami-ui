#include "Hdf5BoundedRead.h"
#include "Hdf5Support.h"

#include <zlib.h>

#include <array>
#include <cstring>
#include <vector>

namespace Hdf5Support {
namespace {

constexpr std::size_t MaximumBytes = 64 * 1024;
constexpr hsize_t MaximumStoredBytes = MaximumBytes + 1024;

struct Filter
{
    H5Z_filter_t id = H5Z_FILTER_ERROR;
};

bool Filters(hid_t properties, std::size_t elementBytes,
             std::array<Filter, 3>& filters, int& count)
{
    count = H5Pget_nfilters(properties);
    if (count < 0 || count > static_cast<int>(filters.size())) return false;
    int previous = -1;
    for (int index = 0; index < count; ++index) {
        unsigned flags = 0;
        std::array<unsigned, 4> parameters{};
        std::size_t parameterCount = parameters.size();
        const auto id = H5Pget_filter2(properties, static_cast<unsigned>(index), &flags,
            &parameterCount, parameters.data(), 0, nullptr, nullptr);
        if ((flags & ~static_cast<unsigned>(H5Z_FLAG_OPTIONAL)) != 0 ||
            parameterCount > parameters.size()) return false;
        int order = -1;
        if (id == H5Z_FILTER_SHUFFLE) {
            order = 0;
            if (parameterCount != 1 || parameters[0] != elementBytes) return false;
        } else if (id == H5Z_FILTER_DEFLATE) {
            order = 1;
            if (parameterCount != 1 || parameters[0] > 9) return false;
        } else if (id == H5Z_FILTER_FLETCHER32) {
            order = 2;
            if (parameterCount != 0) return false;
        } else return false;
        if (order <= previous) return false;
        previous = order;
        filters[static_cast<std::size_t>(index)].id = id;
    }
    return true;
}

// Fletcher's end-around-carry sums over big-endian 16-bit words, with a
// zero-padded low byte for odd lengths. HDF5 stores the resulting uint32 LE.
// See the pinned HDF5 H5checksum.c/H5Zfletcher32.c for format compatibility.
quint32 Fletcher(const unsigned char* bytes, std::size_t size)
{
    quint32 first = 0;
    quint32 second = 0;
    for (std::size_t offset = 0; offset < size; offset += 2) {
        const quint32 word = static_cast<quint32>(bytes[offset]) << 8U |
            (offset + 1 < size ? static_cast<quint32>(bytes[offset + 1]) : 0U);
        first += word;
        first = (first & 0xffffU) + (first >> 16U);
        second += first;
        second = (second & 0xffffU) + (second >> 16U);
    }
    first = (first & 0xffffU) + (first >> 16U);
    second = (second & 0xffffU) + (second >> 16U);
    return second << 16U | first;
}

bool RemoveChecksum(std::vector<unsigned char>& bytes)
{
    if (bytes.size() < 4) return false;
    const std::size_t payload = bytes.size() - 4;
    const quint32 stored = static_cast<quint32>(bytes[payload]) |
        static_cast<quint32>(bytes[payload + 1]) << 8U |
        static_cast<quint32>(bytes[payload + 2]) << 16U |
        static_cast<quint32>(bytes[payload + 3]) << 24U;
    const quint32 calculated = Fletcher(bytes.data(), payload);
    // HDF5 also admits the pre-1.6.3 checksum whose two 16-bit words each
    // have their bytes swapped. Keep that narrowly defined compatibility.
    const quint32 legacy = (calculated & 0x00ff00ffU) << 8U |
        (calculated & 0xff00ff00U) >> 8U;
    if (stored != calculated && stored != legacy) return false;
    bytes.resize(payload);
    return true;
}

bool Inflate(std::vector<unsigned char>& bytes, std::size_t expected)
{
    if (bytes.empty() || bytes.size() > MaximumStoredBytes || expected == 0 ||
        expected > MaximumBytes) return false;
    std::vector<unsigned char> decoded(expected);
    z_stream stream{};
    stream.next_in = bytes.data();
    stream.avail_in = static_cast<uInt>(bytes.size());
    stream.next_out = decoded.data();
    stream.avail_out = static_cast<uInt>(decoded.size());
    if (inflateInit(&stream) != Z_OK) return false;
    const int status = inflate(&stream, Z_FINISH);
    const bool complete = status == Z_STREAM_END && stream.total_out == expected &&
        stream.total_in == bytes.size() && stream.avail_in == 0;
    const bool closed = inflateEnd(&stream) == Z_OK;
    if (!complete || !closed) return false;
    bytes = std::move(decoded);
    return true;
}

bool Unshuffle(std::vector<unsigned char>& bytes, std::size_t elementBytes,
               std::size_t expected)
{
    if (bytes.size() != expected || expected % elementBytes != 0) return false;
    if (elementBytes == 1) return true;
    const std::size_t cells = expected / elementBytes;
    std::vector<unsigned char> decoded(expected);
    for (std::size_t byte = 0; byte < elementBytes; ++byte)
        for (std::size_t cell = 0; cell < cells; ++cell)
            decoded[cell * elementBytes + byte] = bytes[byte * cells + cell];
    bytes = std::move(decoded);
    return true;
}

bool DecodeChunk(hid_t dataset, hid_t fileType, hid_t nativeType, hid_t properties,
                 const hsize_t* offset, std::size_t expected, std::size_t elementBytes,
                 const std::array<Filter, 3>& filters, int filterCount,
                 std::vector<unsigned char>& decoded, const LoadControl& control)
{
    if (control.isCancelled()) return false;
    hsize_t stored = 0;
    if (H5Dget_chunk_storage_size(dataset, offset, &stored) < 0) {
        // Some HDF5 index implementations report a missing sparse chunk as
        // an error here. Confirm absence through the explicit address query;
        // other lookup failures must not turn into fabricated fill values.
        unsigned unusedMask = 0;
        haddr_t address = HADDR_UNDEF;
        hsize_t queried = 0;
        if (H5Dget_chunk_info_by_coord(dataset, offset, &unusedMask, &address, &queried) < 0 ||
            queried != 0 || address != HADDR_UNDEF) return false;
        stored = 0;
    }
    if (stored > MaximumStoredBytes) return false;
    if (stored == 0) {
        H5D_fill_value_t fill = H5D_FILL_VALUE_UNDEFINED;
        std::array<unsigned char, sizeof(double)> value{};
        if (H5Pfill_value_defined(properties, &fill) < 0 || fill == H5D_FILL_VALUE_UNDEFINED ||
            H5Pget_fill_value(properties, nativeType, value.data()) < 0) return false;
        decoded.resize(expected);
        for (std::size_t cell = 0; cell < expected; cell += elementBytes)
            std::memcpy(decoded.data() + cell, value.data(), elementBytes);
        return !control.isCancelled();
    }
    decoded.resize(static_cast<std::size_t>(stored));
    std::size_t capacity = decoded.size();
    uint32_t skipped = 0;
    // The explicit v2 API receives buffer capacity too, retaining the bound if
    // a concurrently modified file changes its raw size after the first query.
    if (H5Dread_chunk2(dataset, H5P_DEFAULT, offset, &skipped, decoded.data(), &capacity) < 0 ||
        capacity != static_cast<std::size_t>(stored) || control.isCancelled()) return false;
    const uint32_t knownMask = filterCount == 0 ? 0U : (1U << static_cast<unsigned>(filterCount)) - 1U;
    if ((skipped & ~knownMask) != 0) return false;
    for (int index = filterCount - 1; index >= 0; --index) {
        if (control.isCancelled()) return false;
        if ((skipped & (1U << static_cast<unsigned>(index))) != 0) continue;
        const auto filter = filters[static_cast<std::size_t>(index)].id;
        if (filter == H5Z_FILTER_FLETCHER32) {
            if (!RemoveChecksum(decoded)) return false;
        } else if (filter == H5Z_FILTER_DEFLATE) {
            if (!Inflate(decoded, expected)) return false;
        } else if (!Unshuffle(decoded, elementBytes, expected)) return false;
    }
    if (decoded.size() != expected || control.isCancelled()) return false;
    return H5Tconvert(fileType, nativeType, expected / elementBytes, decoded.data(),
        nullptr, H5P_DEFAULT) >= 0 && !control.isCancelled();
}

} // namespace

bool ReadSlice(hid_t dataset, hid_t nativeType, int rank,
               const hsize_t* start, const hsize_t* count, void* output,
               const LoadControl& control)
try
{
    if (!output || !start || !count || (rank != 1 && rank != 2) || control.isCancelled()) return false;
    Id type(H5Dget_type(dataset), H5Tclose);
    Id space(H5Dget_space(dataset), H5Sclose);
    Id properties(H5Dget_create_plist(dataset), H5Pclose);
    if (!type || !space || !properties || H5Sget_simple_extent_type(space.get()) != H5S_SIMPLE ||
        H5Sget_simple_extent_ndims(space.get()) != rank ||
        H5Pget_external_count(properties.get()) != 0) return false;
    const std::size_t elementBytes = H5Tget_size(type.get());
    if (rank == 1) {
        if (elementBytes != 1 || H5Tequal(type.get(), H5T_STD_U8LE) <= 0 ||
            H5Tequal(nativeType, H5T_NATIVE_UCHAR) <= 0) return false;
    } else if (elementBytes != sizeof(double) || elementBytes != 8 ||
        (H5Tequal(type.get(), H5T_IEEE_F64LE) <= 0 && H5Tequal(type.get(), H5T_IEEE_F64BE) <= 0) ||
        H5Tequal(nativeType, H5T_NATIVE_DOUBLE) <= 0) return false;
    hsize_t dimensions[2]{};
    if (H5Sget_simple_extent_dims(space.get(), dimensions, nullptr) != rank) return false;
    std::size_t bytes = elementBytes;
    for (int index = 0; index < rank; ++index) {
        if (count[index] == 0 || start[index] >= dimensions[index] ||
            count[index] > dimensions[index] - start[index] || count[index] > MaximumBytes / bytes) return false;
        bytes *= static_cast<std::size_t>(count[index]);
    }
    const auto layout = H5Pget_layout(properties.get());
    std::array<Filter, 3> filters{};
    int filterCount = 0;
    if (!Filters(properties.get(), elementBytes, filters, filterCount)) return false;
    std::vector<unsigned char> result(bytes);
    if (layout == H5D_CONTIGUOUS || layout == H5D_COMPACT) {
        if (filterCount != 0) return false;
        Id memory(H5Screate_simple(rank, count, nullptr), H5Sclose);
        if (!memory || H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, start, nullptr, count, nullptr) < 0 ||
            H5Dread(dataset, nativeType, memory.get(), space.get(), H5P_DEFAULT, result.data()) < 0 ||
            control.isCancelled()) return false;
    } else if (layout == H5D_CHUNKED) {
        hsize_t rawChunks[2]{};
        if (H5Pget_chunk(properties.get(), 2, rawChunks) != rank) return false;
        std::size_t chunkBytes = elementBytes;
        for (int index = 0; index < rank; ++index) {
            if (rawChunks[index] == 0 || rawChunks[index] > MaximumBytes / chunkBytes) return false;
            chunkBytes *= static_cast<std::size_t>(rawChunks[index]);
        }
        // Represent a U8 vector as a single row so a payload slice needs one
        // memcpy per chunk rather than one memcpy per byte.
        const std::array<hsize_t, 2> begin = rank == 1
            ? std::array<hsize_t, 2>{0, start[0]} : std::array<hsize_t, 2>{start[0], start[1]};
        const std::array<hsize_t, 2> length = rank == 1
            ? std::array<hsize_t, 2>{1, count[0]} : std::array<hsize_t, 2>{count[0], count[1]};
        const std::array<hsize_t, 2> chunks = rank == 1
            ? std::array<hsize_t, 2>{1, rawChunks[0]} : std::array<hsize_t, 2>{rawChunks[0], rawChunks[1]};
        const std::array<hsize_t, 2> end{begin[0] + length[0], begin[1] + length[1]};
        std::vector<unsigned char> decoded;
        for (hsize_t row = (begin[0] / chunks[0]) * chunks[0]; row < end[0];) {
            const hsize_t rowEnd = row + std::min(chunks[0], end[0] - row);
            for (hsize_t column = (begin[1] / chunks[1]) * chunks[1]; column < end[1];) {
                const hsize_t columnEnd = column + std::min(chunks[1], end[1] - column);
                const hsize_t offset[2]{rank == 1 ? column : row, rank == 1 ? 0 : column};
                if (!DecodeChunk(dataset, type.get(), nativeType, properties.get(), offset,
                    chunkBytes, elementBytes, filters, filterCount, decoded, control)) return false;
                const hsize_t firstColumn = std::max(column, begin[1]);
                const std::size_t copiedBytes = static_cast<std::size_t>(columnEnd - firstColumn) * elementBytes;
                for (hsize_t currentRow = std::max(row, begin[0]); currentRow < rowEnd; ++currentRow) {
                    const auto sourceCell = static_cast<std::size_t>((currentRow - row) * chunks[1] + firstColumn - column);
                    const auto targetCell = static_cast<std::size_t>((currentRow - begin[0]) * length[1] + firstColumn - begin[1]);
                    std::memcpy(result.data() + targetCell * elementBytes,
                        decoded.data() + sourceCell * elementBytes, copiedBytes);
                }
                column = columnEnd;
            }
            row = rowEnd;
        }
    } else return false;
    if (control.isCancelled()) return false;
    std::memcpy(output, result.data(), result.size());
    return true;
}
catch (...)
{
    return false;
}

} // namespace Hdf5Support
