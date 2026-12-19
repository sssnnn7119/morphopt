"""Use the bindings built with MorphOpt, or standalone packages in a source checkout."""

from importlib.util import find_spec

if find_spec("morphopt._vendor") is not None:
    from ._vendor import cpgeo, torchfea
else:
    import cpgeo
    import torchfea

cad = torchfea.cad
CPGEO = cpgeo.CPGEO

__all__ = ["CPGEO", "cad", "cpgeo", "torchfea"]
