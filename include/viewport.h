#pragma once

// The PSP LCD is physically 480x272.  TATE keeps a logical portrait canvas of
// 272x480 and applies one final clockwise transform when composing to the LCD.
// These value types intentionally do not depend on SDL so layout and host
// tests can use the exact same geometry contract as the PSP renderer.

enum class ViewportOrientation {
  Landscape,
  Tate,
  // Upper-case aliases make the hardware terminology easy to use at call
  // sites without changing the canonical values above.
  LANDSCAPE = Landscape,
  TATE = Tate
};

struct ViewportPoint {
  int x;
  int y;
};

struct ViewportRect {
  int x;
  int y;
  int width;
  int height;
};

class Viewport {
public:
  static const int kLandscapeWidth = 480;
  static const int kLandscapeHeight = 272;
  static const int kTateWidth = 272;
  static const int kTateHeight = 480;

  explicit Viewport(
      ViewportOrientation orientation = ViewportOrientation::Landscape);

  void SetOrientation(ViewportOrientation orientation);
  ViewportOrientation Orientation() const { return orientation; }
  bool IsTate() const { return orientation == ViewportOrientation::Tate; }

  // Logical dimensions are the dimensions layout code should use.  Physical
  // dimensions remain the native SDL/PSP LCD dimensions in both modes.
  int Width() const;
  int Height() const;
  int PhysicalWidth() const { return kLandscapeWidth; }
  int PhysicalHeight() const { return kLandscapeHeight; }

  ViewportRect LogicalBounds() const { return {0, 0, Width(), Height()}; }
  ViewportRect PhysicalBounds() const {
    return {0, 0, PhysicalWidth(), PhysicalHeight()};
  }

  bool ContainsLogical(ViewportPoint point) const;
  bool ContainsPhysical(ViewportPoint point) const;

  // Transform a logical pixel coordinate/rectangle to native LCD space.
  // Rectangles use edge coordinates, so width and height are swapped without
  // an off-by-one. Points use pixel coordinates and remain inside 480x272.
  ViewportPoint TransformPoint(ViewportPoint logical) const;
  ViewportRect TransformRect(ViewportRect logical) const;

  // Inverse transform for input/hit testing and diagnostics.
  ViewportPoint InverseTransformPoint(ViewportPoint physical) const;
  ViewportRect InverseTransformRect(ViewportRect physical) const;

  ViewportPoint LogicalToPhysical(ViewportPoint logical) const {
    return TransformPoint(logical);
  }
  ViewportRect LogicalToPhysical(ViewportRect logical) const {
    return TransformRect(logical);
  }
  ViewportPoint PhysicalToLogical(ViewportPoint physical) const {
    return InverseTransformPoint(physical);
  }
  ViewportRect PhysicalToLogical(ViewportRect physical) const {
    return InverseTransformRect(physical);
  }

private:
  ViewportOrientation orientation;
};
