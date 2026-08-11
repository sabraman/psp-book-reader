#include "viewport.h"

#include <cstdlib>
#include <iostream>

namespace {

void Expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
  }
}

bool Same(ViewportPoint left, ViewportPoint right) {
  return left.x == right.x && left.y == right.y;
}

bool Same(ViewportRect left, ViewportRect right) {
  return left.x == right.x && left.y == right.y && left.width == right.width &&
         left.height == right.height;
}

void TestLandscapeIsIdentity() {
  Viewport viewport;
  Expect(viewport.Width() == 480 && viewport.Height() == 272,
         "landscape dimensions should match the PSP LCD");
  Expect(Same(viewport.TransformPoint({12, 34}), {12, 34}),
         "landscape point transform should be identity");
  Expect(Same(viewport.TransformRect({12, 34, 50, 60}), {12, 34, 50, 60}),
         "landscape rectangle transform should be identity");
}

void TestTateTransformAndInverse() {
  Viewport viewport(ViewportOrientation::Tate);
  Expect(viewport.Width() == 272 && viewport.Height() == 480,
         "TATE dimensions should swap the logical canvas");
  Expect(Same(viewport.TransformPoint({0, 0}), {479, 0}),
         "TATE origin should map to the physical top-right pixel");
  Expect(Same(viewport.TransformPoint({271, 479}), {0, 271}),
         "TATE opposite corner should map to the physical bottom-left");

  const ViewportRect logical = {10, 20, 100, 200};
  const ViewportRect physical = viewport.TransformRect(logical);
  Expect(Same(physical, {260, 10, 200, 100}),
         "TATE rectangle transform should rotate edges exactly once");
  Expect(Same(viewport.TransformRect(viewport.LogicalBounds()),
              viewport.PhysicalBounds()),
         "full TATE canvas should map to the full physical canvas");
  Expect(Same(viewport.InverseTransformRect(physical), logical),
         "rectangle transform should round-trip");
  Expect(Same(viewport.InverseTransformPoint(viewport.TransformPoint({41, 77})),
              {41, 77}),
         "point transform should round-trip");
  Expect(viewport.ContainsLogical({271, 479}) &&
             !viewport.ContainsLogical({272, 479}),
         "logical bounds should be half-open");
  Expect(viewport.ContainsPhysical({479, 271}) &&
             !viewport.ContainsPhysical({480, 271}),
         "physical bounds should be half-open");
}

} // namespace

int main() {
  TestLandscapeIsIdentity();
  TestTateTransformAndInverse();
  std::cout << "viewport tests passed\n";
  return 0;
}
