#ifndef MESH_LOD_HPP_INCLUDED
#define MESH_LOD_HPP_INCLUDED

#include "ModelLoader.hpp"

// Appends simpler levels of the model to its indices, each a shorter list of
// indices over the same vertices, and records them in ModelData::lods. Runs
// once, when the model loads; a model that already has levels or no vertices
// is left alone.
void BuildLods(ModelData& model);

#endif  // MESH_LOD_HPP_INCLUDED
