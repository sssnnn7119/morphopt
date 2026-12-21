# Shared by the SDK build and the desktop targets. VTK resolves transitive dependencies.
set(morphopt_vtk_components
    eigen CommonCore CommonDataModel CommonMath CommonTransforms
    FiltersCore FiltersGeneral FiltersGeometry FiltersSources
    InteractionStyle InteractionWidgets IOGeometry IOXML
    RenderingAnnotation RenderingCore RenderingFreeType RenderingOpenGL2 GUISupportQt)
