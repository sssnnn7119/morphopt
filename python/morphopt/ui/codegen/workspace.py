"""Emit explicit Gauss-point displacement/Jacobian sums into task scripts."""

from __future__ import annotations


def workspace_integral_body(
    reference_point_name: str,
    axes: list[int],
    load_groups: list[list[tuple[str, int]]],
    case_names: list[str],
    weights: list[float],
    tangents: list[list[int]],
    orientations: list[float],
    factor: float = 1.0,
) -> str:
    """Render a function body; the emitted script performs the integral itself.

    Args:
        reference_point_name (str): Registered reference point whose displacement or rotation
            defines the workspace output.
        axes (list[int]): Workspace input/output axes included in the objective.
        load_groups (list[list[tuple[str, int]]]): Independent input groups of existing load
            parameters.
        case_names (list[str]): Names of the registered load cases used by the workspace
            quadrature.
        weights (list[float]): Integration, basis, or rational weights aligned with the
            corresponding points.
        tangents (list[list[int]]): Workspace boundary tangent vectors aligned with quadrature
            samples.
        orientations (list[float]): Signed quadrature-boundary orientations in sample order.
        factor: Signed weight including loss normalization.

    Returns:
        str: Python source that accumulates the signed quadrature contributions.
    """
    planar = len(axes) == 2
    rotational = axes == [3, 4, 5]
    lines = [
        f"reference_point_name = {reference_point_name!r}",
        f"axes = {axes!r}",
        "# Load case, Gauss weight, orientation, tangent input indices.",
        "samples = [",
    ]
    for name, weight, tangent, orientation in zip(
        case_names, weights, tangents, orientations, strict=True
    ):
        sample = (
            (name, weight, orientation, tangent[0])
            if planar
            else (name, weight, orientation, *tangent)
        )
        lines.append(f"    {sample!r},")
    columns = (
        "case_name, weight, orientation, tangent_axis"
        if planar
        else "case_name, weight, orientation, tangent_a_axis, tangent_b_axis"
    )
    lines.extend(
        [
            "]",
            "integral = 0.0",
            f"for {columns} in samples:",
            "    state = states[case_name]",
            "    assembly = state.apply()",
            "    begin, end = assembly.get_rgc_slice(reference_point_name)",
            "    motion = assembly.gc_to_rgc(state.gc)[begin:end][axes]",
            "    rows = assembly.get_free_rgc_indices()",
            "    keep = (rows >= begin) & (rows < end)",
            "    def column(load, parameter):",
            "        values = state.jacobian[load][:, parameter]",
            "        return values.new_zeros(end - begin).index_copy(0, rows[keep] - begin, values[keep])",
        ]
    )
    for index, group in enumerate(load_groups):
        lines.append(f"    jacobian_{index} = (")
        for term_index, (load_name, component) in enumerate(group):
            prefix = "" if term_index == 0 else "+ "
            lines.append(f"        {prefix}column({load_name!r}, {component})")
        lines.append("    )[axes]")
    lines.append(
        "    jacobians = ["
        + ", ".join(f"jacobian_{index}" for index in range(len(load_groups)))
        + "]"
    )
    if planar:
        lines.extend(
            [
                "    tangent = jacobians[tangent_axis]",
                "    # Counter-clockwise boundary: x dy - y dx.",
                "    integrand = motion[0] * tangent[1] - motion[1] * tangent[0]",
            ]
        )
    else:
        if rotational:
            lines.extend(
                [
                    "    # Cubic rotation-volume correction from the workspace definition.",
                    "    rx, ry, rz = motion",
                    "    rotation_flux = (",
                    "        rx - rx**3 / 36.0 - rx * (ry**2 + rz**2) / 12.0,",
                    "        ry - ry**3 / 36.0 - ry * (rx**2 + rz**2) / 12.0,",
                    "        rz - rz**3 / 36.0 - rz * (rx**2 + ry**2) / 12.0,",
                    "    )",
                ]
            )
        flux = "rotation_flux" if rotational else "motion"
        lines.extend(
            [
                "    tangent_a = jacobians[tangent_a_axis]",
                "    tangent_b = jacobians[tangent_b_axis]",
                "    integrand = (",
                f"        {flux}[0] * (tangent_a[1] * tangent_b[2] - tangent_a[2] * tangent_b[1])",
                f"        + {flux}[1] * (tangent_a[2] * tangent_b[0] - tangent_a[0] * tangent_b[2])",
                f"        + {flux}[2] * (tangent_a[0] * tangent_b[1] - tangent_a[1] * tangent_b[0])",
                "    )",
            ]
        )
    divisor = 2.0 if planar else (24.0 if rotational else 3.0)
    lines.extend(
        [
            "    integral = integral + weight * orientation * integrand",
            f"return {factor!r} * abs(integral) / {divisor!r}",
        ]
    )
    return "\n".join(lines)
