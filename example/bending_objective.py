import torch
import torchfea


def objective(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:
    """Maximize the difference in tip rotation about Y between the two pressures.

    Args:
        states (dict): TorchFEA sensitivity states for positive and negative pressure.

    Returns:
        torch.Tensor: Negative minus positive tip rotation about Y in radians.
    """
    ry_offset = 4  # [ux, uy, uz, rx, ry, rz]
    positive = states["load_case_1"]
    assembly = positive.apply()
    begin, _ = assembly.get_rgc_slice("RP_1")
    positive_ry = assembly.gc_to_rgc(positive.gc)[begin + ry_offset]

    negative = states["load_case_2"]
    assembly = negative.apply()
    negative_ry = assembly.gc_to_rgc(negative.gc)[begin + ry_offset]
    return negative_ry - positive_ry
