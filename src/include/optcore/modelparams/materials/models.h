#pragma once

namespace morphopt
{
    /// Constitutive parameters in TorchFEA model order.
    struct MaterialModels
    {
        /// Neo-Hookean material with a logarithmic volumetric term.
        struct NeoHookeanLnJParams
        {
            double m_mu;    ///< Shear modulus in model stress units.
            double m_kappa; ///< Bulk modulus in model stress units.
        };
    };
}
