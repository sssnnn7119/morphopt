

import os
os.environ['KMP_DUPLICATE_LIB_OK'] = 'True'

import tempfile

import morphopt
import torch
import importlib.util
import matplotlib.pyplot as plt

torch.set_default_dtype(torch.float64)
torch.set_default_device('cuda:0')

def readhistoryparams(path_result: str, iteration: int = -1):
    spec = importlib.util.spec_from_file_location("MAIN_SCRIPT_FOR_RESTART", path_result + '/scripts/' + 'MAIN_SCRIPT_FOR_RESTART.py')
    MAIN_SCRIPT_FOR_RESTART = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(MAIN_SCRIPT_FOR_RESTART)


    Controller: morphopt.Controller = MAIN_SCRIPT_FOR_RESTART.ThisController

    controller: morphopt.Controller = Controller()

    controller._load_history(path_result=path_result, target_iteration=iteration)

    
    with tempfile.TemporaryDirectory(prefix='morphopt_') as tmpdir:
        fe = controller.params.create_feamodel(tmpdir + '/')

    return fe


if __name__ == "__main__":

    fe = readhistoryparams('d:/Work/results/locomotion/FRONT_T20260421_190912_YCX/', iteration=124)
    import torchfea
    import pyvista as pv
    from morphopt.optcore.mesh import surface_mesh

    fe.solver.add_step(torchfea.assembly.WorkCondition("pressure", {
        name: torchfea.loads.PressureParameters(0.08) for name in ("P_s1", "P_s2", "P_s3")
    }))
    result, = fe.solve()
    runtime = fe.assembly.get_runtime()
    start, end = runtime.get_rgc_slice("final_model")
    displacement = runtime.gc_to_rgc(result.gc)[start:end].reshape(-1, 3)
    instance = fe.assembly.get_instance("final_model")
    pv_mesh = surface_mesh(instance.get_part(), instance.get_runtime().nodes + displacement, "surface_0_All")
    pv_mesh["U"] = displacement.norm(dim=1).detach().cpu().numpy()

    plotter = pv.Plotter(window_size=(1400, 900))
    plotter.set_background('white')
    plotter.add_mesh(
        pv_mesh,
        scalars="U",
        cmap="jet",
        show_edges=False,
        smooth_shading=True,
        lighting=True,
        scalar_bar_args={
            'title': 'Displacement',
            'title_font_size': 14,
            'label_font_size': 12,
            'vertical': True,
        },
    )
    
    plotter.add_axes(line_width=1, color='black')
    plotter.enable_lightkit()
    plotter.view_isometric()
    plotter.show(title='Abaqus-style displacement plot')

    raise NotImplementedError
