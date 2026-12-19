#include "shapeopt/objectivefuncs/distancesurface.h"

#include "optcore/logging.h"
#include "shapeopt/surfaces/grouped_basis.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace morphopt
{
    Distance::Distance(const Json &p_settings, std::size_t p_surface_count)
    {
        using namespace detail;
        const auto &matrix = p_settings.at("min_distance");
        require(matrix.is_array() && matrix.size() == p_surface_count, "Invalid min_distance row count");
        for (const auto &row : matrix)
        {
            require(row.is_array() && row.size() == p_surface_count, "Invalid min_distance column count");
            for (const auto &distance : row)
            {
                require(distance.is_number() && distance >= 0, "Invalid min_distance value");
            }
        }
        matrix.get_to(this->m_min_distance);
    }

    void Distance::initialize(const std::vector<ShapeSamples> &p_blocks)
    {
        std::vector<Tensor> positions, areas;
        std::vector<std::size_t> owner;
        for (std::size_t i = 0; i < p_blocks.size(); ++i)
        {
            const auto &block = p_blocks[i];
            positions.push_back((*block.m_basis)(block.m_origin).select(1, 2));
            areas.push_back(block.m_area);
            owner.insert(owner.end(), block.m_area.size(0), i);
        }
        const auto device = positions.front().device();
        this->m_areas = at::cat(areas);
        double radius = 0;
        for (const auto &row : this->m_min_distance)
        {
            radius = std::max(radius, 1.5 * *std::max_element(row.begin(), row.end()));
        }
        auto points = at::cat(positions).cpu().contiguous();
        auto data = points.data_ptr<double>();
        std::vector<long> left, right;
        std::vector<double> gaps;
        // Each pair within the cutoff lies in the current cell or one of its 26 neighbors.
        std::map<std::array<long, 3>, std::vector<long>> cells;
        for (long b = 0; radius > 0 && b < points.size(0); ++b)
        {
            std::array<long, 3> key;
            for (int k = 0; k < 3; ++k)
            {
                key[k] = long(std::floor(data[3 * b + k] / radius));
            }
            for (long x = key[0] - 1; x <= key[0] + 1; ++x)
            {
                for (long y = key[1] - 1; y <= key[1] + 1; ++y)
                {
                    for (long z = key[2] - 1; z <= key[2] + 1; ++z)
                    {
                        auto found = cells.find({x, y, z});
                        if (found == cells.end())
                        {
                            continue;
                        }
                        for (long a : found->second)
                        {
                            double d2 = 0;
                            for (int k = 0; k < 3; ++k)
                            {
                                double d = data[3 * a + k] - data[3 * b + k];
                                d2 += d * d;
                            }
                            if (d2 > radius * radius || (owner[a] == owner[b] && d2 <= 0.09 * radius * radius))
                            {
                                continue;
                            }
                            left.push_back(a);
                            right.push_back(b);
                            gaps.push_back(m_min_distance[owner[a]][owner[b]]);
                        }
                    }
                }
            }
            cells[key].push_back(b);
        }
        log_message("shapeopt.objectivefuncs.distancesurface",
                    std::format("Distance Objective Function: {} point pairs within threshold {}", left.size(), radius),
                    "DEBUG");
        this->m_first = at::tensor(left, at::kLong).to(device);
        this->m_second = at::tensor(right, at::kLong).to(device);
        this->m_required = at::tensor(gaps, at::kDouble).to(device);
    }

    void Distance::clear()
    {
        this->m_first.reset();
        this->m_second.reset();
        this->m_required.reset();
        this->m_areas.reset();
    }

    Tensor Distance::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe, bool p_measure)
    {
        auto r = at::cat(p_values.m_positions), n = at::cat(p_values.m_normals);
        auto detached = n.detach();
        std::vector<Tensor> facing;
        constexpr long batch = 262144;
        for (long start = 0; start < this->m_first.numel(); start += batch)
        {
            auto left = this->m_first.slice(0, start, start + batch);
            auto right = this->m_second.slice(0, start, start + batch);
            facing.push_back((detached.index({left}) * detached.index({right})).sum(1) < 0);
        }
        if (facing.empty())
        {
            return p_values.m_controls.front().sum() * 0;
        }
        auto ids = at::nonzero(at::cat(facing)).flatten();
        auto a = this->m_first.index({ids}), b = this->m_second.index({ids});
        auto required = this->m_required.index({ids});
        auto distance = (r.index({a}) - r.index({b})).norm(2, 1);
        auto scale = at::where(required > 0, required, at::full_like(required, 0.01));
        auto z = ((required - distance + 0.01 - 0.01) / scale + (0.05 - p_tolerance)) / (0.05 + p_tolerance);
        auto [active, penalty] = this->m_barrier.penalty(z, p_probe, p_measure);
        a = a.index({active});
        b = b.index({active});
        auto dot = (n.index({a}) * n.index({b})).sum(1);
        auto t = (0. - dot.clamp(-0.7, 0.)) / 0.7;
        auto angle = (6 * t.square() - 15 * t + 10) * t.pow(3);
        return (penalty * angle * this->m_areas.index({a}) * this->m_areas.index({b})).sum();
    }
}
