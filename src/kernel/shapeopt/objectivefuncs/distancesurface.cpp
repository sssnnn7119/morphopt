#include "shapeopt/objectivefuncs/distancesurface.h"

#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/shape_samples.h"
#include "utils/logging.h"
#include "utils/validation.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>

namespace morphopt
{
    Distance::Distance(std::vector<std::vector<double>> p_distances) : m_min_distance(std::move(p_distances))
    {
        m_barrier.m_name = "Distance";
        for (const auto &row : m_min_distance)
        {
            detail::require(row.size() == m_min_distance.size(), "Invalid min_distance column count");
            for (double distance : row)
            {
                detail::require(distance >= 0, "Invalid min_distance value");
            }
        }
    }

    void Distance::validate(const BoundaryPart &p_part) const
    {
        detail::require(m_min_distance.size() == p_part.m_surfaceinterfaces.size(), "Invalid min_distance row count");
    }

    void Distance::for_each_pair(const at::Tensor &p_points, double p_radius,
                                 const std::function<void(int64_t, int64_t, double)> &p_visit)
    {
        auto points = p_points.cpu().contiguous();
        auto data = points.data_ptr<double>();
        // Each pair within the cutoff lies in the current cell or one of its 26 neighbors.
        std::map<std::array<int64_t, 3>, std::vector<int64_t>> cells;
        for (int64_t b = 0; p_radius > 0 && b < points.size(0); ++b)
        {
            std::array<int64_t, 3> key;
            for (int k = 0; k < 3; ++k)
            {
                key[k] = int64_t(std::floor(data[3 * b + k] / p_radius));
            }
            for (int64_t x = key[0] - 1; x <= key[0] + 1; ++x)
            {
                for (int64_t y = key[1] - 1; y <= key[1] + 1; ++y)
                {
                    for (int64_t z = key[2] - 1; z <= key[2] + 1; ++z)
                    {
                        auto found = cells.find({x, y, z});
                        if (found == cells.end())
                        {
                            continue;
                        }
                        for (int64_t a : found->second)
                        {
                            double d2 = 0;
                            for (int k = 0; k < 3; ++k)
                            {
                                double d = data[3 * a + k] - data[3 * b + k];
                                d2 += d * d;
                            }
                            if (d2 <= p_radius * p_radius)
                            {
                                p_visit(a, b, d2);
                            }
                        }
                    }
                }
            }
            cells[key].push_back(b);
        }
    }

    void Distance::initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &)
    {
        std::vector<Tensor> positions, areas;
        std::vector<std::size_t> owner;
        for (std::size_t i = 0; i < p_blocks.size(); ++i)
        {
            const auto &block = p_blocks[i];
            positions.push_back(block.reference_positions());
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
        std::vector<int64_t> left, right;
        std::vector<double> gaps;
        for_each_pair(at::cat(positions), radius,
                      [&](int64_t p_a, int64_t p_b, double p_squared)
                      {
                          if (owner[p_a] == owner[p_b] && p_squared <= 0.09 * radius * radius)
                          {
                              return;
                          }
                          left.push_back(p_a);
                          right.push_back(p_b);
                          gaps.push_back(this->m_min_distance[owner[p_a]][owner[p_b]]);
                      });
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
        constexpr int64_t batch = 262144;
        for (int64_t start = 0; start < this->m_first.numel(); start += batch)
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
