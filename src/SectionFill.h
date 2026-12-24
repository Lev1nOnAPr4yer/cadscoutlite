#pragma once
#include "StepLoader.h"

#include <vector>

// The filled face where a section plane cuts one part, worked out from the part's triangles (no graphics card involved).
struct SectionFill {
    // Triangles, 6 floats per point: position xyz, then the direction (along the plane) in which the drawing may widen the
    // piece by a fraction of a pixel, so that no gaps show between neighbouring pieces.
    std::vector<float> vertices;
};

// axis 0/1/2 = X/Y/Z; the kept side is coordinate <= position, or >= position with flip (as Viewport::clipPlane).
// Surfaces that do not close (sheets) give no face; small gaps in an outline are closed.
SectionFill sectionFill(const Model& model, const std::vector<PartRange>& ranges, int axis, float position, bool flip);
