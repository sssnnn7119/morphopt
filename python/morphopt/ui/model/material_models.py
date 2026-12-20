"""Parameter names exposed by the built-in C++ constitutive models."""

MATERIAL_MODEL_PARAMETERS: dict[str, tuple[str, ...]] = {
    "LinearElastic": ("E", "nu"),
    "NeoHookean": ("mu", "kappa"),
    "NeoHookeanLnJ": ("mu", "kappa"),
    "MooneyRivlin": ("c10", "c01", "kappa"),
    "Yeoh": ("c1", "c2", "c3", "kappa"),
    "Gent": ("mu", "Jm", "kappa"),
    "ArrudaBoyce": ("mu", "N", "kappa"),
    "Ogden": ("mu", "alpha", "kappa"),
}
MATERIAL_MODEL_CHOICES = tuple(MATERIAL_MODEL_PARAMETERS)
