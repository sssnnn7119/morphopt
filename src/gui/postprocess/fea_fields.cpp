#include <vtk_eigen.h>
#include VTK_EIGEN(Eigenvalues)
#include <vtkHexahedron.h>
#include <vtkQuadraticHexahedron.h>
#include <vtkQuadraticTetra.h>
#include <vtkQuadraticWedge.h>
#include <vtkTetra.h>
#include <vtkWedge.h>

#include "fea_fields.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>
#include <ostream>
#include <stdexcept>

namespace morphopt::gui::fea
{
    namespace
    {
        using Matrix = Eigen::Matrix3d;
        using Vector = Eigen::Vector3d;

        struct IntegrationPoint
        {
            std::array<double, 20> values;
            std::array<double, 60> gradients;
            double weight;
        };

        /// Use the TorchFEA point order. VTK maps the prism axis and all brick axes to [0,1].
        std::vector<IntegrationPoint> quadrature(int width)
        {
            std::vector<IntegrationPoint> rule;
            auto add = [&]<typename Cell>(const Point &r, double w)
            {
                auto &point = rule.emplace_back();
                point.weight = w;
                Cell::InterpolationFunctions(r.data(), point.values.data());
                Cell::InterpolationDerivs(r.data(), point.gradients.data());
            };
            constexpr double g = .5 / std::numbers::sqrt3;
            constexpr double h = .5 * .7745966692414834;
            constexpr double v[]{.5 - h, .5, .5 + h};
            constexpr double w[]{5. / 18, 4. / 9, 5. / 18};
            switch (width)
            {
            case 4:
                add.operator()<vtkTetra>({.25, .25, .25}, 1. / 6);
                break;
            case 10:
                for (int i = 0; i < 4; ++i)
                {
                    Point r{.1381966, .1381966, .1381966};
                    if (i)
                    {
                        r[i - 1] = .5854102;
                    }
                    add.operator()<vtkQuadraticTetra>(r, 1. / 24);
                }
                break;
            case 6:
                for (double z : {.5 + g, .5 - g})
                {
                    add.operator()<vtkWedge>({1. / 3, 1. / 3, z}, .25);
                }
                break;
            case 15:
                for (int i = 0; i < 3; ++i)
                {
                    for (int j = 0; j < 3; ++j)
                    {
                        add.operator()<vtkQuadraticWedge>({j == 1 ? 2. / 3 : 1. / 6, j == 2 ? 2. / 3 : 1. / 6, v[i]},
                                                          w[i] / 6);
                    }
                }
                break;
            case 8:
                for (double z : {.5 - g, .5 + g})
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        add.operator()<vtkHexahedron>({i == 1 || i == 2 ? .5 + g : .5 - g, i >= 2 ? .5 + g : .5 - g, z},
                                                      .125);
                    }
                }
                break;
            case 20:
                for (int i = 0; i < 3; ++i)
                {
                    for (int j = 0; j < 3; ++j)
                    {
                        for (int k = 0; k < 3; ++k)
                        {
                            add.operator()<vtkQuadraticHexahedron>({v[i], v[j], v[k]}, w[i] * w[j] * w[k]);
                        }
                    }
                }
                break;
            default:
                throw std::runtime_error("Unsupported solid integration rule");
            }
            return rule;
        }

        struct Law
        {
            const Material &material;
            size_t row, count;

            /// Recover the material Cauchy stress and energy in the global frame.
            /// The supported material laws are isotropic, so no local basis change is needed.
            std::pair<Matrix, double> evaluate(const Matrix &f, double j, const Matrix &strain, size_t q,
                                               size_t nq) const
            {
                const auto field = [&](const Values &data)
                {
                    return data.at(data.size() == 1 ? 0 : data.size() == count ? row : row * nq + q);
                };
                const auto &type = material.type;
                const auto &p = material.parameters;
                const auto scale = material.weights.empty() ? 1. : field(material.weights);
                const auto identity = Matrix::Identity();
                if (type == "LinearElastic")
                {
                    const auto young = field(p[0]), nu = field(p[1]);
                    const double mu = .5 * young / (1. + nu), lambda = 2 * mu * nu / (1. - 2 * nu);
                    const Matrix second = 2 * mu * strain + lambda * strain.trace() * identity;
                    return {scale / j * f * second * f.transpose(), .5 * scale * (second.cwiseProduct(strain)).sum()};
                }

                const double kappa = field(p.back());
                const Matrix b = std::pow(j, -2. / 3) * (f * f.transpose());
                const auto i1 = b.trace();
                const auto x = i1 - 3.;
                double energy = .5 * kappa * (j - 1) * (j - 1);
                double pressure = kappa * (j - 1);
                if (type == "NeoHookeanLnJ")
                {
                    energy = .5 * kappa * std::log(j) * std::log(j);
                    pressure = kappa * std::log(j) / j;
                }
                else if (material.abaqusVolume)
                {
                    energy = .5 * kappa * (.5 * (j * j - 1) - std::log(j));
                    pressure = .5 * kappa * (j * j - 1) / j;
                }
                Matrix tau = Matrix::Zero();
                if (type == "Ogden")
                {
                    Eigen::SelfAdjointEigenSolver<Matrix> spectral(b);
                    const auto &basis = spectral.eigenvectors();
                    for (size_t term = 0; term < p[0].size(); ++term)
                    {
                        const double mu = p[0][term], alpha = p[1].at(term);
                        const Vector powers = spectral.eigenvalues().array().pow(.5 * alpha);
                        energy += 2 * mu / (alpha * alpha) * (powers.sum() - 3);
                        tau += 2 * mu / alpha * basis * powers.asDiagonal() * basis.transpose();
                    }
                }
                else
                {
                    const auto a = field(p[0]);
                    double w1 = .5 * a;
                    if (type == "MooneyRivlin")
                    {
                        const auto c01 = field(p[1]);
                        energy += a * x + c01 * (.5 * (i1 * i1 - b.squaredNorm()) - 3.);
                        w1 = a;
                        tau = 2 * c01 * (i1 * b - b * b);
                    }
                    else if (type == "Yeoh")
                    {
                        const auto c2 = field(p[1]), c3 = field(p[2]);
                        energy += x * (a + x * (c2 + x * c3));
                        w1 = a + x * (2 * c2 + 3 * x * c3);
                    }
                    else if (type == "Gent")
                    {
                        const auto limit = field(p[1]);
                        const auto remaining = 1 - x / limit;
                        energy -= .5 * a * limit * std::log(remaining);
                        w1 /= remaining;
                    }
                    else if (type == "ArrudaBoyce")
                    {
                        const auto n = field(p[1]);
                        const double c[]{.5, 1. / (20 * n), 11. / (1050 * n * n), 19. / (7000 * n * n * n),
                                         519. / (673750 * n * n * n * n)};
                        double power = 1, reference = 1;
                        w1 = 0.;
                        for (int k = 0; k < 5; ++k)
                        {
                            w1 += a * (k + 1) * c[k] * power;
                            power *= i1;
                            reference *= 3;
                            energy += a * c[k] * (power - reference);
                        }
                    }
                    else
                    {
                        energy += w1 * x;
                    }
                    tau += 2 * w1 * b;
                }
                return {scale * ((tau - tau.trace() / 3 * identity) / j + pressure * identity), scale * energy};
            }
        };

        /// A region can overlap another, so each element carries its own list of contributions.
        std::vector<std::vector<Law>> materials(const Block &block)
        {
            std::vector<std::vector<Law>> laws(block.rows.size());
            for (const auto &[key, material] : block.materials)
            {
                const auto region = block.regions.find(key);
                const bool all = region == block.regions.end();
                const auto count = all ? block.rows.size() : region->second.size();
                for (size_t row = 0; row < count; ++row)
                {
                    laws.at(all ? row : region->second[row]).push_back({material, row, count});
                }
            }
            return laws;
        }
    }

    std::vector<Components> project(const QString &name, const Part &part, const std::vector<Point> &nodes,
                                    const std::vector<Point> &displacements, std::ofstream &elements)
    {
        std::vector<Components> totals(nodes.size());
        std::vector<size_t> count(nodes.size());
        for (const auto &[key, block] : part.blocks)
        {
            const auto rule = quadrature(block.type.mid(3).toInt());
            const auto laws = materials(block);
            const auto prefix =
                ("\"" + QString(name).replace("\"", "\"\"") + "\",\"" + QString(key).replace("\"", "\"\"") + "\",")
                    .toStdString();
            for (size_t index = 0; index < block.rows.size(); ++index)
            {
                const auto &row = block.rows[index];
                const auto width = row.size();
                Vector center = Vector::Zero();
                for (auto id : row)
                {
                    center += Vector::Map(nodes[id].data());
                }
                center /= double(width);
                double volume = 0;
                Components mean{};
                for (size_t q = 0; q < rule.size(); ++q)
                {
                    const auto &gp = rule[q];
                    Matrix jacobian = Matrix::Zero(), derivative = Matrix::Zero();
                    Vector point = Vector::Zero();
                    for (size_t i = 0; i < width; ++i)
                    {
                        const auto x = Vector::Map(nodes[row[i]].data());
                        const auto u = Vector::Map(displacements[row[i]].data());
                        const Eigen::RowVector3d dn(gp.gradients[i], gp.gradients[i + width],
                                                    gp.gradients[i + 2 * width]);
                        jacobian.noalias() += x * dn;
                        derivative.noalias() += u * dn;
                        point += gp.values[i] * x;
                    }
                    const auto weight = gp.weight * jacobian.determinant();
                    if (!(weight > 0))
                    {
                        throw std::runtime_error("Nonpositive reference volume in " + key.toStdString());
                    }
                    const Matrix f = Matrix::Identity() + derivative * jacobian.inverse();
                    const double j = f.determinant();
                    if (!(j > 0))
                    {
                        throw std::runtime_error("Cannot compute Cauchy stress for inverted elements in " +
                                                 key.toStdString());
                    }
                    const Matrix e = .5 * (f.transpose() * f - Matrix::Identity());
                    Matrix s = Matrix::Zero();
                    double energy = 0;
                    for (const auto &law : laws[index])
                    {
                        const auto [stress, density] = law.evaluate(f, j, e, q, rule.size());
                        s += stress;
                        energy += density;
                    }
                    const auto mises = std::sqrt(1.5 * (s - s.trace() / 3 * Matrix::Identity()).squaredNorm());
                    const Components fields{mises,   s(0, 0), s(1, 1), s(2, 2), s(0, 1), s(0, 2), s(1, 2),
                                            e(0, 0), e(1, 1), e(2, 2), e(0, 1), e(0, 2), e(1, 2), energy};
                    volume += weight;
                    for (size_t k = 0; k < fields.size(); ++k)
                    {
                        mean[k] += weight * fields[k];
                    }
                    if (!elements.is_open())
                    {
                        continue;
                    }
                    elements << prefix << index + 1 << ',' << q + 1;
                    for (int i = 0; i < 3; ++i)
                    {
                        elements << ',' << center[i];
                    }
                    for (int i = 0; i < 3; ++i)
                    {
                        elements << ',' << point[i];
                    }
                    elements << ',' << energy << ',' << weight << ',' << energy * weight;
                    for (int i : {1, 2, 3, 4, 5, 6, 0, 7, 8, 9, 10, 11, 12})
                    {
                        elements << ',' << fields[i];
                    }
                    elements << '\n';
                }
                if (!std::ranges::all_of(mean, [](double v) { return std::isfinite(v); }))
                {
                    continue;
                }
                for (const auto id : row)
                {
                    for (size_t k = 0; k < mean.size(); ++k)
                    {
                        totals[id][k] += mean[k] / volume;
                    }
                    ++count[id];
                }
            }
        }
        for (size_t i = 0; i < totals.size(); ++i)
        {
            for (auto &v : totals[i])
            {
                v = count[i] ? v / count[i] : std::numeric_limits<double>::quiet_NaN();
            }
        }
        return totals;
    }
}
