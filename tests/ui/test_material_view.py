"""Material display controls filter archived grids without altering design data."""

from dataclasses import replace
from types import SimpleNamespace

import numpy as np
import pyvista as pv
import pytest
from PySide6.QtWidgets import QApplication

from morphopt.postprocess.snapshots import SavedComponent
from morphopt.postprocess.visualization import add_design_component, draw_history_scene
from morphopt.ui.widgets.observation_pages import UpdatableStructurePage
from morphopt.ui.widgets.scene_layers import layer_style


@pytest.fixture
def saved_material(tmp_path):
    grid = pv.ImageData(dimensions=(5, 3, 3), spacing=(.25, .5, .5))
    grid.point_data['density'] = grid.points[:, 0] * 10
    grid.field_data['density_max'] = [10.]
    path = tmp_path / 'density.vti'
    grid.save(path)
    return SavedComponent('Material', 'density', 'SIMP_BSPFieldMaterials', {'mesh_0': path})


def draw_material(plotter, component, style):
    add_design_component(plotter, component, geometry_color='blue', ambient=.2,
                         diffuse=.8, specular=.1, specular_power=20.,
                         boundary_shell_opacity=.3, layers={'material': style})


@pytest.mark.parametrize(('threshold', 'minimum_x'), [(0., 0.), (.5, .25), (.8, .75)])
def test_material_cutoff_uses_relative_density_and_keeps_source_grid(saved_material, threshold, minimum_x):
    original = saved_material.mesh('mesh_0')['density'].copy()
    style = layer_style('mesh_0', 'surface', 'blue', density=True)
    style.update(density_threshold=threshold, scalar_bar=False)
    plotter = pv.Plotter(off_screen=True)
    try:
        draw_material(plotter, saved_material, style)
        assert plotter.actors['material'].mapper.dataset.bounds[0] == pytest.approx(minimum_x)
        assert not plotter.scalar_bars
        np.testing.assert_array_equal(saved_material.mesh('mesh_0')['density'], original)
    finally:
        plotter.close()


def test_material_controls_retain_settings_across_iteration_and_component_changes(saved_material):
    app = QApplication.instance() or QApplication([])
    page = UpdatableStructurePage()
    try:
        page._component = saved_material
        page._sync_layers()
        controls = page.controls
        assert controls.form.isRowVisible(controls.density_threshold)
        assert controls.form.isRowVisible(controls.colormap)
        assert controls.form.isRowVisible(controls.edges)
        controls.density_threshold.setValue(.8)
        controls.colormap.setCurrentIndex(controls.colormap.findData('gray'))
        controls.scalar_bar.setChecked(False)
        controls.edges.setChecked(True)
        controls.line_width.setValue(2.)
        controls.opacity.setValue(.4)
        settings = controls.styles
        page._sync_layers()
        assert controls.styles == settings
        page._component = replace(saved_material, category='Part', name='geometry')
        page._sync_layers()
        assert not controls.form.isRowVisible(controls.density_threshold)
        page._component = saved_material
        page._sync_layers()
        assert controls.styles == settings
        assert controls.density_threshold.value() == .8
        assert controls.colormap.currentData() == 'gray'
        controls.scalars.setChecked(False)
        assert controls.form.isRowVisible(controls.color)
        assert not controls.form.isRowVisible(controls.colormap)
        assert not controls.form.isRowVisible(controls.scalar_bar)
    finally:
        page.viewport.close()
        page.close()
        page.deleteLater()
        app.processEvents()


def test_history_export_uses_material_contour_and_appearance_settings(saved_material):
    layer = layer_style('mesh_0', 'surface', '#ff0000', density=True)
    layer.update(density_threshold=.8, colormap='gray', scalar_bar=False,
                 opacity=.4, edges=True, line_width=2.)
    archive = SimpleNamespace(design_view_component=lambda *args: saved_material)
    style = dict(background='white', geometry_color='blue', mesh_ambient=.2,
                 mesh_diffuse=.8, mesh_specular=.1, mesh_specular_power=20.,
                 boundary_shell_opacity=.3, design_layers={'material': layer})
    target = dict(category='Material', name='density', view='layers')
    plotter = pv.Plotter(off_screen=True)
    try:
        assert draw_history_scene(plotter, archive, 1, 'design', target, style)
        actor = plotter.actors['material']
        assert actor.mapper.dataset.bounds[0] == pytest.approx(.75)
        assert actor.mapper.lookup_table.cmap.name == 'gray'
        assert actor.prop.opacity == pytest.approx(.4)
        assert actor.prop.show_edges
        assert actor.prop.line_width == 2.
        assert not plotter.scalar_bars
        layer.update(scalars=False, scalar_bar=True)
        draw_history_scene(plotter, archive, 2, 'design', target, style)
        actor = plotter.actors['material']
        assert not actor.mapper.scalar_visibility
        assert actor.prop.color.hex_rgb == '#ff0000'
        assert not plotter.scalar_bars
    finally:
        plotter.close()


def test_empty_material_selection_adds_no_actor(saved_material):
    grid = saved_material.mesh('mesh_0')
    grid['density'] = np.full(grid.n_points, 2.)
    grid.save(saved_material.files['mesh_0'])
    layer = layer_style('mesh_0', 'surface', 'blue', density=True)
    plotter = pv.Plotter(off_screen=True)
    try:
        draw_material(plotter, saved_material, layer)
        assert not plotter.actors
        assert not plotter.scalar_bars
    finally:
        plotter.close()


@pytest.mark.parametrize(('background', 'text_color'), [('white', (0., 0., 0.)), ('black', (1., 1., 1.))])
def test_material_color_bar_contrasts_with_view_and_export_background(saved_material, background, text_color):
    layer = layer_style('mesh_0', 'surface', 'blue', density=True)
    plotter = pv.Plotter(off_screen=True)
    try:
        plotter.set_background(background)
        draw_material(plotter, saved_material, layer)
        assert len(plotter.scalar_bars) == 1
        legend = next(iter(plotter.scalar_bars.values()))
        assert legend.GetLabelTextProperty().GetColor() == text_color
    finally:
        plotter.close()
