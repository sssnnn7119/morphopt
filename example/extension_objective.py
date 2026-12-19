import torch
import torchfea


def objective(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:
    """Maximize the difference in tip displacement along Z between the two pressures.

    Args:
        states (dict): TorchFEA sensitivity states for positive and negative pressure.

    Returns:
        torch.Tensor: Negative minus positive tip displacement along Z in model length units.
    """
    uz_offset = 2  # [ux, uy, uz, rx, ry, rz]
    positive = states["load_case_1"]
    assembly = positive.apply()
    begin, _ = assembly.get_rgc_slice("RP_1")
    positive_uz = assembly.gc_to_rgc(positive.gc)[begin + uz_offset]

    negative = states["load_case_2"]
    assembly = negative.apply()
    negative_uz = assembly.gc_to_rgc(negative.gc)[begin + uz_offset]
    return negative_uz - positive_uz
