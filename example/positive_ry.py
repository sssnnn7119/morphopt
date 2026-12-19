import torch
import torchfea


def positive_ry(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:
    """Read the actuator tip rotation at positive pressure.

    Args:
        states (dict): TorchFEA sensitivity states indexed by load case.

    Returns:
        torch.Tensor: Differentiable rotation about Y in radians.
    """
    state = states["load_case_1"]
    assembly = state.apply()
    begin, _ = assembly.get_rgc_slice("RP_1")
    ry_offset = 4  # [ux, uy, uz, rx, ry, rz]
    return assembly.gc_to_rgc(state.gc)[begin + ry_offset]
