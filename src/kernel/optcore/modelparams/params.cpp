#include "optcore/modelparams/params.h"

namespace morphopt
{
    namespace fs = std::filesystem;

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

    std::unique_ptr<torchfea::FEAController> Params::create_feamodel()
    {
        auto fe = this->m_feamodel.create_fea(this->m_geometry.generate());
        this->m_materials.set_materials(*fe);
        fe->initialize();
        this->m_num_elements = 0;
        this->m_num_nodes = 0;
        for (const auto &part : this->m_geometry.interfaces())
        {
            const auto &definition = *fe->get_definition().get_parts().at(part->m_name);
            this->m_num_elements += definition.get_elements().at("C3D4")->m_elems.size() * part->instances().size();
            this->m_num_nodes += definition.m_parameters.get_node_count() * part->instances().size();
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
