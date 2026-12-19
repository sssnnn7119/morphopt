#pragma once

#include <ATen/core/Tensor.h>
#include <memory>
#include <variant>
#include <vector>

namespace torchfea
{
    struct MaterialDefinition;
}

namespace morphopt
{
    /// Constitutive parameters in TorchFEA model order.
    struct MaterialModels
    {
        /// Isotropic linear elasticity.
        struct LinearElasticParams
        {
            double m_E;  ///< Young's modulus.
            double m_nu; ///< Poisson's ratio.
        };

        /// Compressible Neo-Hookean material.
        struct NeoHookeanParams
        {
            double m_mu;    ///< Shear modulus.
            double m_kappa; ///< Bulk modulus.
        };

        /// Neo-Hookean material with a logarithmic volumetric term.
        struct NeoHookeanLnJParams
        {
            double m_mu;    ///< Shear modulus.
            double m_kappa; ///< Bulk modulus.
        };

        /// Two-parameter Mooney-Rivlin law.
        struct MooneyRivlinParams
        {
            double m_c10;   ///< First invariant coefficient.
            double m_c01;   ///< Second invariant coefficient.
            double m_kappa; ///< Bulk modulus.
        };

        /// Third-order Yeoh law.
        struct YeohParams
        {
            double m_c1;    ///< Linear coefficient.
            double m_c2;    ///< Quadratic coefficient.
            double m_c3;    ///< Cubic coefficient.
            double m_kappa; ///< Bulk modulus.
        };

        /// Gent model with finite chain extensibility.
        struct GentParams
        {
            double m_mu;    ///< Shear modulus.
            double m_Jm;    ///< Limiting invariant increment.
            double m_kappa; ///< Bulk modulus.
        };

        /// Arruda-Boyce eight-chain model.
        struct ArrudaBoyceParams
        {
            double m_mu;    ///< Shear modulus.
            double m_N;     ///< Chain length.
            double m_kappa; ///< Bulk modulus.
        };

        /// Ogden law with one modulus per exponent.
        struct OgdenParams
        {
            std::vector<double> m_mu;    ///< Shear moduli.
            std::vector<double> m_alpha; ///< Principal stretch exponents.
            double m_kappa;              ///< Bulk modulus.
        };

        using MaterialParameters =
            std::variant<LinearElasticParams, NeoHookeanParams, NeoHookeanLnJParams, MooneyRivlinParams, YeohParams,
                         GentParams, ArrudaBoyceParams, OgdenParams>;

        /// Flatten the declared inputs in the order of the material fields.
        ///
        /// @param[in] p_model Constitutive parameters.
        /// @return Double precision design coordinates, including all Ogden terms.
        static at::Tensor parameters(const MaterialParameters &p_model);

        /// Bind a constitutive law to the declared values or the local adjoint design.
        ///
        /// @param[in] p_model Law and field layout.
        /// @param[in] p_design Optional flat design in parameter order.
        /// @return TorchFEA definition retaining the supplied gradient graph.
        static std::shared_ptr<torchfea::MaterialDefinition> create_material(const MaterialParameters &p_model,
                                                                             const at::Tensor &p_design = {});
    };
}
