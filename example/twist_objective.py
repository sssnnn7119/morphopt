import torch
import torchfea


def objective(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:
    """Maximize the difference in tip rotation about Z between the two pressures.

    Args:
        states (dict): TorchFEA sensitivity states for positive and negative pressure.

    Returns:
        torch.Tensor: Negative minus positive tip rotation about Z in radians.
    """
    rz_offset = 5  # [ux, uy, uz, rx, ry, rz]
    positive = states["load_case_1"]
    assembly = positive.apply()
    begin, _ = assembly.get_rgc_slice("RP_1")
    positive_rz = assembly.gc_to_rgc(positive.gc)[begin + rz_offset]

    negative = states["load_case_2"]
    assembly = negative.apply()
    negative_rz = assembly.gc_to_rgc(negative.gc)[begin + rz_offset]
    return negative_rz - positive_rz
