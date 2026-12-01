module;

#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iconv.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nuxe/macros.h>

export module nuxe.format.msb;

import nuxe.error;
import nuxe.io.reader;

export namespace nuxe {

enum class msb_format { dark_souls, dark_souls2_scholar };

// Placements only: no meshes, event interpretation or DS2 generator params.
struct map_part {
    std::size_t offset;
    std::string name;
    std::uint32_t type;
    std::int32_t model_index;
    std::array<float, 3> position;
    std::array<float, 3> rotation;
    std::array<float, 3> scale;
    std::optional<std::int32_t> entity_id;
};

} // namespace nuxe

namespace {

class msb_reader {
  public:
    explicit msb_reader(std::span<const std::byte> bytes, bool scholar)
        : bytes_(bytes), scholar_(scholar) {}

    template <std::integral T>
    fn at(std::size_t offset) const -> nuxe::result<T> {
        let input = nuxe::reader{bytes_};
        if (const let seek = input.seek(offset); !seek)
            return std::unexpected(seek.error());
        return input.read<T>();
    }

    fn offset_at(std::size_t offset) const -> nuxe::result<std::size_t> {
        const let value =
            scholar_ ? at<std::uint64_t>(offset)
                     : at<std::uint32_t>(offset).transform(
                           [](std::uint32_t n) -> std::uint64_t { return n; });
        if (!value)
            return std::unexpected(value.error());
        if (*value > bytes_.size())
            return std::unexpected(nuxe::invalid_offset{*value, bytes_.size()});
        return static_cast<std::size_t>(*value);
    }

    fn relative(std::size_t start, std::size_t field) const
        -> nuxe::result<std::size_t> {
        const let offset = offset_at(start + field);
        if (!offset)
            return std::unexpected(offset.error());
        if (*offset == 0 || *offset > bytes_.size() - start)
            return std::unexpected(nuxe::invalid_header{start + field});
        return start + *offset;
    }

    fn text(std::size_t offset, bool wide) const -> nuxe::result<std::string> {
        if (offset >= bytes_.size())
            return std::unexpected(nuxe::invalid_offset{offset, bytes_.size()});
        const let stride = wide ? std::size_t{2} : std::size_t{1};
        let end = offset;
        while (end <= bytes_.size() - stride &&
               (bytes_[end] != std::byte{} ||
                (wide && bytes_[end + 1] != std::byte{})))
            end += stride;
        if (end > bytes_.size() - stride)
            return std::unexpected(nuxe::invalid_header{offset});
        struct converter {
            iconv_t value;
            ~converter() {
                if (value != reinterpret_cast<iconv_t>(-1))
                    iconv_close(value);
            }
        };
        const let conversion =
            converter{iconv_open("UTF-8", wide ? "UTF-16LE" : "CP932")};
        if (conversion.value == reinterpret_cast<iconv_t>(-1))
            return std::unexpected(nuxe::invalid_header{offset});
        let output = std::string((end - offset) * 3 + 1, '\0');
        let *input = reinterpret_cast<char *>(
            const_cast<std::byte *>(bytes_.data() + offset));
        let remaining = end - offset;
        let *destination = output.data();
        let capacity = output.size();
        if (iconv(conversion.value, &input, &remaining, &destination,
                  &capacity) == static_cast<std::size_t>(-1))
            return std::unexpected(nuxe::invalid_header{offset});
        output.resize(output.size() - capacity);
        return output;
    }

    fn vector_at(std::size_t offset) const
        -> nuxe::result<std::array<float, 3>> {
        let vector = std::array<float, 3>{};
        for (std::size_t axis = 0; axis < vector.size(); ++axis) {
            const let bits = at<std::uint32_t>(offset + axis * 4);
            if (!bits)
                return std::unexpected(bits.error());
            vector[axis] = std::bit_cast<float>(*bits);
            if (!std::isfinite(vector[axis]))
                return std::unexpected(nuxe::invalid_header{offset + axis * 4});
        }
        return vector;
    }

    fn part(std::size_t start) const -> nuxe::result<nuxe::map_part> {
        const let name_offset = relative(start, 0);
        if (!name_offset)
            return std::unexpected(name_offset.error());
        let name = text(*name_offset, scholar_);
        if (!name)
            return std::unexpected(name.error());
        const let type = at<std::uint32_t>(start + (scholar_ ? 8 : 4));
        const let model =
            scholar_ ? at<std::int16_t>(start + 12)
                           .transform(
                               [](std::int16_t n) -> std::int32_t { return n; })
                     : at<std::int32_t>(start + 12);
        if (!type)
            return std::unexpected(type.error());
        if (!model)
            return std::unexpected(model.error());
        const let transform = start + (scholar_ ? 16 : 20);
        const let position = vector_at(transform);
        const let rotation = vector_at(transform + 12);
        const let scale = vector_at(transform + 24);
        if (!position)
            return std::unexpected(position.error());
        if (!rotation)
            return std::unexpected(rotation.error());
        if (!scale)
            return std::unexpected(scale.error());
        let entity = std::optional<std::int32_t>{};
        if (!scholar_) {
            const let data = relative(start, 88);
            if (!data)
                return std::unexpected(data.error());
            const let id = at<std::int32_t>(*data);
            if (!id)
                return std::unexpected(id.error());
            entity = *id;
        }
        return nuxe::map_part{start,
                              std::move(*name),
                              scholar_ ? *type & 0xffU : *type,
                              *model,
                              *position,
                              *rotation,
                              *scale,
                              entity};
    }

    fn parse() const -> nuxe::result<std::vector<nuxe::map_part>> {
        if (bytes_.size() < 16)
            return std::unexpected(nuxe::truncated_input{0, 16, bytes_.size()});
        if (scholar_) {
            constexpr let header = std::array<unsigned char, 16>{
                'M', 'S', 'B', ' ', 1, 0, 0, 0, 16, 0, 0, 0, 0, 0, 1, 255};
            for (std::size_t index = 0; index < header.size(); ++index)
                if (std::to_integer<unsigned char>(bytes_[index]) !=
                    header[index])
                    return std::unexpected(nuxe::invalid_header{index});
        }
        constexpr let ds1_tables =
            std::array<std::string_view, 4>{"MODEL_PARAM_ST", "EVENT_PARAM_ST",
                                            "POINT_PARAM_ST", "PARTS_PARAM_ST"};
        constexpr let ds2_tables = std::array<std::string_view, 8>{
            "MODEL_PARAM_ST",          "EVENT_PARAM_ST",
            "POINT_PARAM_ST",          "ROUTE_PARAM_ST",
            "LAYER_PARAM_ST",          "PARTS_PARAM_ST",
            "MAPSTUDIO_PARTS_POSE_ST", "MAPSTUDIO_BONE_NAME_STRING"};
        const let tables = scholar_
                               ? std::span<const std::string_view>{ds2_tables}
                               : std::span<const std::string_view>{ds1_tables};
        let start = scholar_ ? std::size_t{16} : std::size_t{0};
        let parts = std::vector<nuxe::map_part>{};
        for (const let expected : tables) {
            const let version = at<std::uint32_t>(start);
            const let count = at<std::uint32_t>(start + (scholar_ ? 4 : 8));
            const let name_offset = offset_at(start + (scholar_ ? 8 : 4));
            if (!version)
                return std::unexpected(version.error());
            if (!count)
                return std::unexpected(count.error());
            if (!name_offset)
                return std::unexpected(name_offset.error());
            const let expected_version =
                scholar_ && expected != "MAPSTUDIO_PARTS_POSE_ST" &&
                        expected != "MAPSTUDIO_BONE_NAME_STRING"
                    ? 5U
                    : 0U;
            if (*version != expected_version || *count == 0)
                return std::unexpected(nuxe::invalid_header{start});
            const let name = text(*name_offset, scholar_);
            if (!name)
                return std::unexpected(name.error());
            if (*name != expected)
                return std::unexpected(nuxe::invalid_header{*name_offset});
            const let entries = start + (scholar_ ? 16 : 12);
            const let width = scholar_ ? std::size_t{8} : std::size_t{4};
            if (entries > bytes_.size() ||
                *count > (bytes_.size() - entries) / width)
                return std::unexpected(nuxe::invalid_header{start});
            if (expected == "PARTS_PARAM_ST") {
                for (std::size_t index = 0; index + 1 < *count; ++index) {
                    const let offset = offset_at(entries + index * width);
                    if (!offset)
                        return std::unexpected(offset.error());
                    let entry = part(*offset);
                    if (!entry)
                        return std::unexpected(entry.error());
                    parts.push_back(std::move(*entry));
                }
            }
            const let next = offset_at(entries + (*count - 1) * width);
            if (!next)
                return std::unexpected(next.error());
            start = *next;
            if ((expected == tables.back()) != (start == 0))
                return std::unexpected(nuxe::invalid_header{start});
        }
        return parts;
    }

  private:
    std::span<const std::byte> bytes_;
    bool scholar_;
};

} // namespace

export namespace nuxe {

fn parse_msb_parts(std::span<const std::byte> bytes, msb_format format)
    -> result<std::vector<map_part>> {
    return msb_reader{bytes, format == msb_format::dark_souls2_scholar}.parse();
}

} // namespace nuxe
