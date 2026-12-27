#include "solid.h"

#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace morphopt::gui::fea
{
    namespace
    {
        // S1, S2, ... use the same outward winding as the TorchFEA solid elements.
        const std::vector<Indices> &sides(const Block &block)
        {
            static const std::map<size_t, std::vector<Indices>> faces{
                {4, {{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}},
                {6, {{0, 2, 1}, {3, 4, 5}, {0, 1, 4, 3}, {1, 2, 5, 4}, {2, 0, 3, 5}}},
                {8, {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {0, 4, 7, 3}}},
                {10, {{0, 2, 1, 6, 5, 4}, {0, 1, 3, 4, 8, 7}, {1, 2, 3, 5, 9, 8}, {0, 3, 2, 7, 9, 6}}},
                {15,
                 {{0, 2, 1, 8, 7, 6},
                  {3, 4, 5, 9, 10, 11},
                  {0, 1, 4, 3, 6, 13, 9, 12},
                  {1, 2, 5, 4, 7, 14, 10, 13},
                  {2, 0, 3, 5, 8, 12, 11, 14}}},
                {20,
                 {{0, 3, 2, 1, 11, 10, 9, 8},
                  {4, 5, 6, 7, 12, 13, 14, 15},
                  {0, 1, 5, 4, 8, 17, 12, 16},
                  {1, 2, 6, 5, 9, 18, 13, 17},
                  {2, 3, 7, 6, 10, 19, 14, 18},
                  {0, 4, 7, 3, 16, 15, 19, 11}}}};
            return faces.at(block.rows.at(0).size());
        }

        using Face = std::array<qint64, 8>;

        struct FaceHash
        {
            size_t operator()(const Face &face) const noexcept
            {
                size_t hash = 0;
                for (const auto node : face)
                {
                    hash ^= std::hash<qint64>{}(node) + 0x9e3779b9U + (hash << 6) + (hash >> 2);
                }
                return hash;
            }
        };
    }

    std::vector<Triangle> triangles(const Part &part, const std::vector<FaceGroup> &groups)
    {
        // TorchFEA groups by interpolation (T3, T6, Q4, Q8), then by triangle within a face.
        static const std::pair<size_t, std::vector<Triangle>> local[]{
            {3, {{0, 1, 2}}},
            {6, {{0, 3, 5}, {1, 4, 3}, {2, 5, 4}, {3, 4, 5}}},
            {4, {{0, 1, 2}, {0, 2, 3}}},
            {8, {{0, 4, 7}, {1, 5, 4}, {2, 6, 5}, {3, 7, 6}, {7, 4, 5}, {7, 5, 6}}}};
        std::vector<Triangle> result;
        for (const auto &[width, pieces] : local)
        {
            for (const auto &[a, b, c] : pieces)
            {
                for (const auto &[name, rows, face] : groups)
                {
                    const auto &block = part.blocks.at(name);
                    const auto &side = sides(block).at(face);
                    if (side.size() == width)
                    {
                        for (const auto row : rows)
                        {
                            const auto &nodes = block.rows.at(row);
                            result.push_back({nodes.at(side[a]), nodes.at(side[b]), nodes.at(side[c])});
                        }
                    }
                }
            }
        }
        return result;
    }

    std::vector<FaceGroup> exteriorGroups(const Part &part)
    {
        // Assemble in block, face and row order. Shared faces must agree on all midside nodes.
        std::vector<FaceGroup> groups;
        {
            std::unordered_map<Face, std::pair<size_t, size_t>, FaceHash> owners;
            for (const auto &[name, block] : part.blocks)
            {
                if (block.rows.empty())
                {
                    continue;
                }
                qint64 face = 0;
                for (const auto &side : sides(block))
                {
                    groups.push_back({name, {}, face++});
                    auto &rows = groups.back().rows;
                    for (size_t i = 0; i < block.rows.size(); ++i)
                    {
                        Face key;
                        key.fill(-1);
                        for (size_t j = 0; j < side.size(); ++j)
                        {
                            key[j] = block.rows[i].at(side[j]);
                            if (static_cast<size_t>(key[j]) >= part.nodes.size())
                            {
                                throw std::runtime_error("Invalid node index in solid element");
                            }
                        }
                        std::sort(key.begin(), key.end());
                        const auto [it, first] = owners.try_emplace(key, groups.size() - 1, rows.size());
                        if (first)
                        {
                            rows.push_back(static_cast<qint64>(i));
                        }
                        else
                        {
                            const auto [group, index] = it->second;
                            groups[group].rows[index] = -1;
                        }
                    }
                }
            }
        }
        for (auto &group : groups)
        {
            std::erase(group.rows, qint64{-1});
        }
        std::erase_if(groups, [](const auto &group) { return group.rows.empty(); });
        return groups;
    }

    std::vector<Triangle> exterior(const Part &part)
    {
        return triangles(part, exteriorGroups(part));
    }
}
