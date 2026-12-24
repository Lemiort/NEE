#ifndef MESH_LOD_HPP_INCLUDED
#define MESH_LOD_HPP_INCLUDED

#include "ModelLoader.hpp"

// Appends simpler levels of the model, with vertices of their own, and records
// them in ModelData::lods. Runs once, when the model loads; a model that
// already has levels or no vertices is left alone. No two parts may share
// vertices, as is true of every loaded model.
void BuildLods(ModelData& model);

#endif  // MESH_LOD_HPP_INCLUDED
