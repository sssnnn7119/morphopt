#include "optcore/modelparams/params.h"

#include <pybind11/pybind11.h>

namespace morphopt
{
    namespace fs = std::filesystem;
    namespace py = pybind11;

    Params::Params(const Json &p_nodes)
        : m_geometry(p_nodes.at("geometry")), m_feamodel(p_nodes.at("loads"), p_nodes.at("steps"), m_geometry),
          m_materials(p_nodes.at("materials"), m_geometry)
    {
    }

    void Params::reinitialize(const fs::path &p_log, int p_step)
    {
        for (auto &part : this->m_geometry.interfaces())
        {
            part->reinitialize(p_log / "geometry" / part->m_name, p_step);
        }
    }

    py::object Params::create_feamodel(const fs::path &p_cache)
    {
        auto assembly = this->m_geometry.generate(p_cache);
        auto fe = this->m_feamodel.create_fea(assembly);
        this->m_materials.set_materials(fe);
        fe.attr("initialize")();
        this->m_num_elements = 0;
        this->m_num_nodes = 0;
        for (const auto &part : this->m_geometry.interfaces())
        {
            py::object definition = assembly.attr("parts")[py::str(part->m_name)];
            this->m_num_elements +=
                py::len(definition.attr("get_element")("C3D4").attr("elems")) * part->instances().size();
            this->m_num_nodes += py::len(definition.attr("parameters").attr("nodes")) * part->instances().size();
        }
        return fe;
    }

    void Params::save(const fs::path &p_log, int p_step) const
    {
        for (const auto &part : this->m_geometry.interfaces())
        {
            part->save(p_log / "geometry" / part->m_name, p_step);
        }
    }
}
