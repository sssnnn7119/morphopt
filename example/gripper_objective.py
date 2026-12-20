import torch
import torchfea


def objective(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:
    """Minimize the signed jaw displacement during closing.

    Args:
        states (dict): TorchFEA sensitivity states indexed by load case.

    Returns:
        torch.Tensor: Differentiable Y displacement of the jaw in model units.
    """
    state = states["close"]
    assembly = state.apply()
    begin, _ = assembly.get_rgc_slice("RP_tip")
    uy_offset = 1  # [ux, uy, uz, rx, ry, rz]
    return assembly.gc_to_rgc(state.gc)[begin + uy_offset]
