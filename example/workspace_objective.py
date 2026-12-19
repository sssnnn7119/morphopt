import torch
import torchfea


def objective(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:
    """Maximize the tip pose workspace by integrating over the six pressure faces.

    Args:
        states (dict): The 24 equilibria with derivatives for all three pressures.

    Returns:
        torch.Tensor: Negative workspace volume in (ux, uz, ry) coordinates.
    """
    layout = states["workspace_1_case_1"].apply()
    begin, _ = layout.get_rgc_slice("RP_tip")
    components = begin + torch.tensor([0, 2, 4])
    # Jacobian rows contain only free coordinates. Fixed components have zero slope.
    active, rows = torch.where(components[:, None] == layout.get_free_rgc_indices())

    pressures = ("pressure_1", "pressure_2", "pressure_3")
    flux = []
    for i in range(24):
        state = states[f"workspace_1_case_{i + 1}"]
        pose = state.apply().gc_to_rgc(state.gc)[components]
        # Each pressure axis has four Gauss points on its lower face, then four on its upper face.
        axis = i // 8
        normal = -1 if i % 8 < 4 else 1
        tangents = pose.new_zeros((2, 3))
        for j in range(2):
            pressure = pressures[(axis + j + 1) % 3]
            tangents[j, active] = state.jacobian[pressure][rows, 0]
        area = torch.linalg.cross(tangents[0], tangents[1])
        flux.append(normal * torch.dot(pose, area))

    # Each two-point Gauss weight on [0, 0.06] is half the pressure range.
    return -(torch.stack(flux) * (0.06 / 2) ** 2).sum().abs() / 3
