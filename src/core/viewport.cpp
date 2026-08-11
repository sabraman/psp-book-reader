#include "viewport.h"

const int Viewport::kLandscapeWidth;
const int Viewport::kLandscapeHeight;
const int Viewport::kTateWidth;
const int Viewport::kTateHeight;

Viewport::Viewport(ViewportOrientation initialOrientation)
    : orientation(initialOrientation) {}

void Viewport::SetOrientation(ViewportOrientation newOrientation) {
  orientation = newOrientation;
}

int Viewport::Width() const {
  return IsTate() ? kTateWidth : kLandscapeWidth;
}

int Viewport::Height() const {
  return IsTate() ? kTateHeight : kLandscapeHeight;
}

bool Viewport::ContainsLogical(ViewportPoint point) const {
  return point.x >= 0 && point.y >= 0 && point.x < Width() &&
         point.y < Height();
}

bool Viewport::ContainsPhysical(ViewportPoint point) const {
  return point.x >= 0 && point.y >= 0 && point.x < PhysicalWidth() &&
         point.y < PhysicalHeight();
}

ViewportPoint Viewport::TransformPoint(ViewportPoint logical) const {
  if (!IsTate())
    return logical;

  // Clockwise rotation around the 480x272 physical canvas.  The -1 is for a
  // pixel coordinate; rectangle transforms below use edge coordinates.
  return {kLandscapeWidth - 1 - logical.y, logical.x};
}

ViewportRect Viewport::TransformRect(ViewportRect logical) const {
  if (!IsTate())
    return logical;

  return {kLandscapeWidth - logical.y - logical.height, logical.x,
          logical.height, logical.width};
}

ViewportPoint Viewport::InverseTransformPoint(ViewportPoint physical) const {
  if (!IsTate())
    return physical;

  return {physical.y, kLandscapeWidth - 1 - physical.x};
}

ViewportRect Viewport::InverseTransformRect(ViewportRect physical) const {
  if (!IsTate())
    return physical;

  return {physical.y, kLandscapeWidth - physical.x - physical.width,
          physical.height, physical.width};
}
