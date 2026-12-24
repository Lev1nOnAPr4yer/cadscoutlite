#pragma once
#include "StepLoader.h"

// Fills Model::edgeFacing: for every edge line of a closed solid, which way its two neighbouring triangles face. A line
// whose triangles both face away lies on the back of the solid and can never be seen; the view then leaves it out. The
// depth test alone let such lines through on thin parts (a wing's rear side showed on its front).
void computeEdgeFacing(Model& model);
