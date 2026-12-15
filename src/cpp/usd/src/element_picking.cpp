#include "usdcc/usd/element_picking.h"

#include <pxr/base/gf/math.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/types.h>
#include <pxr/usd/usdGeom/curves.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/pointBased.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {

GfVec3d faceMiddle(const ElementShape& shape, std::size_t face) {
    GfVec3d middle(0.0);
    const int n = shape.faceCounts[face];
    for (int i = 0; i < n; ++i) middle += shape.points[std::size_t(shape.faceIndices[shape.faceStarts[face] + std::size_t(i)])];
    return n > 0 ? middle / double(n) : middle;
}

// Newell's normal: any polygon's, unnormalized faces of zero area give zero.
GfVec3d faceNormal(const ElementShape& shape, std::size_t face) {
    GfVec3d normal(0.0);
    const int n = shape.faceCounts[face];
    const std::size_t start = shape.faceStarts[face];
    for (int i = 0; i < n; ++i) {
        const GfVec3d& a = shape.points[std::size_t(shape.faceIndices[start + std::size_t(i)])];
        const GfVec3d& b = shape.points[std::size_t(shape.faceIndices[start + std::size_t((i + 1) % n)])];
        normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
        normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
        normal[2] += (a[0] - b[0]) * (a[1] + b[1]);
    }
    return shape.flipped ? -normal : normal;
}

// Whether each face faces the camera; all true when `throughSurface`.
std::vector<bool> facingFaces(const ElementShape& shape, const ElementView& view, bool throughSurface) {
    std::vector<bool> facing(shape.faceCounts.size(), throughSurface);
    if (throughSurface) return facing;
    for (std::size_t face = 0; face < facing.size(); ++face) {
        if (shape.faceValid[face]) facing[face] = view.facing(faceMiddle(shape, face), faceNormal(shape, face));
    }
    return facing;
}

// Whether each element of `domain` is on a face that faces the camera, as elementsInRect() says.
std::vector<bool> visibleElements(const ElementShape& shape, const std::string& domain, const ElementView& view, bool throughSurface) {
    const std::size_t count = shape.count(domain);
    if (throughSurface || !shape.isMesh()) return std::vector<bool>(count, true);
    const std::vector<bool> facing = facingFaces(shape, view, throughSurface);
    std::vector<bool> visible(count, false);
    if (domain == kFacesDomain) return facing;
    for (std::size_t face = 0; face < facing.size(); ++face) {
        if (!facing[face]) continue;
        const std::size_t start = shape.faceStarts[face];
        for (int i = 0; i < shape.faceCounts[face]; ++i) {
            const std::size_t corner = start + std::size_t(i);
            if (domain == kCornersDomain) {
                visible[corner] = true;
            } else if (domain == kPointsDomain) {
                visible[std::size_t(shape.faceIndices[corner])] = true;
            } else if (domain == kEdgesDomain) {
                visible[shape.cornerEdges[corner]] = true;
            }
        }
    }
    // Loose points, on no face, are always seen.
    if (domain == kPointsDomain) {
        std::vector<bool> onFace(count, false);
        for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
            if (!shape.faceValid[face]) continue;
            for (int i = 0; i < shape.faceCounts[face]; ++i) onFace[std::size_t(shape.faceIndices[shape.faceStarts[face] + std::size_t(i)])] = true;
        }
        for (std::size_t point = 0; point < count; ++point) {
            if (!onFace[point]) visible[point] = true;
        }
    }
    return visible;
}

// Möller and Trumbore's: the distance along the ray, if it crosses the triangle in front.
std::optional<double> hitTriangle(const GfRay& ray, const GfVec3d& a, const GfVec3d& b, const GfVec3d& c) {
    const GfVec3d& direction = ray.GetDirection();
    const GfVec3d ab = b - a, ac = c - a;
    const GfVec3d p = GfCross(direction, ac);
    const double determinant = GfDot(ab, p);
    if (std::abs(determinant) < 1e-18) return std::nullopt;
    const double inverse = 1.0 / determinant;
    const GfVec3d s = ray.GetStartPoint() - a;
    const double u = GfDot(s, p) * inverse;
    if (u < 0.0 || u > 1.0) return std::nullopt;
    const GfVec3d q = GfCross(s, ab);
    const double v = GfDot(direction, q) * inverse;
    if (v < 0.0 || u + v > 1.0) return std::nullopt;
    const double t = GfDot(ac, q) * inverse;
    if (t < 0.0) return std::nullopt;
    return t;
}

double distanceToSegment(const GfVec3d& point, const GfVec3d& a, const GfVec3d& b) {
    const GfVec3d ab = b - a;
    const double length = GfDot(ab, ab);
    const double t = length > 0.0 ? std::clamp(GfDot(point - a, ab) / length, 0.0, 1.0) : 0.0;
    return (point - (a + ab * t)).GetLength();
}

std::vector<std::size_t> starts(const VtIntArray& counts) {
    std::vector<std::size_t> result;
    result.reserve(counts.size());
    std::size_t at = 0;
    for (const int count : counts) {
        result.push_back(at);
        at += std::size_t(std::max(count, 0));
    }
    return result;
}

void sortUnique(std::vector<std::size_t>& indices) {
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
}

}  // namespace

// --- ElementShape ---------------------------------------------------------------------------

std::vector<std::string> ElementShape::domains() const {
    if (instances) return {kInstancesDomain};
    if (isMesh()) return {kPointsDomain, kEdgesDomain, kFacesDomain, kCornersDomain};
    if (!curveCounts.empty()) return {kPointsDomain, kCurvesDomain};
    return {kPointsDomain};
}

std::size_t ElementShape::count(const std::string& domain) const {
    if (instances) return domain == kInstancesDomain ? points.size() : 0;
    if (domain == kPointsDomain) return points.size();
    if (domain == kFacesDomain) return faceCounts.size();
    if (domain == kCornersDomain) return faceIndices.size();
    if (domain == kEdgesDomain) return edges.size();
    if (domain == kCurvesDomain) return curveCounts.size();
    return 0;
}

std::size_t ElementShape::faceOfCorner(std::size_t corner) const {
    const auto after = std::upper_bound(faceStarts.begin(), faceStarts.end(), corner);
    return after == faceStarts.begin() ? 0 : std::size_t(after - faceStarts.begin()) - 1;
}

std::optional<GfVec3d> ElementShape::centre(const std::string& domain, std::size_t index) const {
    if (index >= count(domain)) return std::nullopt;
    if (domain == kPointsDomain || domain == kInstancesDomain) return points[index];
    if (domain == kFacesDomain) {
        if (!faceValid[index]) return std::nullopt;
        return faceMiddle(*this, index);
    }
    if (domain == kCornersDomain) {
        const std::size_t face = faceOfCorner(index);
        if (!faceValid[face]) return std::nullopt;
        const GfVec3d& point = points[std::size_t(faceIndices[index])];
        return point + (faceMiddle(*this, face) - point) * 0.25;
    }
    if (domain == kEdgesDomain) return (points[std::size_t(edges[index].first)] + points[std::size_t(edges[index].second)]) * 0.5;
    if (domain == kCurvesDomain) {
        const std::size_t start = curveStarts[index];
        const int n = curveCounts[index];
        if (n <= 0 || start + std::size_t(n) > points.size()) return std::nullopt;
        return points[start + std::size_t(n / 2)];
    }
    return std::nullopt;
}

std::optional<ElementShape> elementShape(const UsdPrim& prim, UsdTimeCode time) {
    if (!prim) return std::nullopt;
    ElementShape shape;
    shape.prim = prim.GetPath();
    const GfMatrix4d toWorld = UsdGeomXformable(prim) ? UsdGeomXformable(prim).ComputeLocalToWorldTransform(time) : GfMatrix4d(1.0);
    VtVec3fArray points;
    if (const UsdGeomPointInstancer instancer{prim}) {
        if (!instancer.GetPositionsAttr().Get(&points, time)) return std::nullopt;
        shape.instances = true;
    } else if (const UsdGeomPointBased pointBased{prim}) {
        if (!pointBased.GetPointsAttr().Get(&points, time)) return std::nullopt;
    } else {
        return std::nullopt;
    }
    if (points.empty()) return std::nullopt;
    shape.points.reserve(points.size());
    for (const GfVec3f& point : points) shape.points.push_back(toWorld.Transform(GfVec3d(point)));

    if (const UsdGeomMesh mesh{prim}) {
        VtIntArray counts, indices;
        if (mesh.GetFaceVertexCountsAttr().Get(&counts, time) && mesh.GetFaceVertexIndicesAttr().Get(&indices, time) && !counts.empty()) {
            shape.faceCounts.assign(counts.begin(), counts.end());
            shape.faceIndices.assign(indices.begin(), indices.end());
            shape.faceStarts = starts(counts);
            TfToken orientation;
            mesh.GetOrientationAttr().Get(&orientation);
            shape.flipped = (orientation == UsdGeomTokens->leftHanded) != (toWorld.GetDeterminant() < 0.0);
            shape.faceValid.assign(counts.size(), false);
            shape.cornerEdges.assign(indices.size(), 0);
            std::map<std::pair<int, int>, std::size_t> edgeOf;
            for (std::size_t face = 0; face < counts.size(); ++face) {
                const int n = counts[face];
                const std::size_t start = shape.faceStarts[face];
                bool valid = n >= 3 && start + std::size_t(n) <= indices.size();
                for (int i = 0; valid && i < n; ++i) {
                    const int point = indices[start + std::size_t(i)];
                    valid = point >= 0 && std::size_t(point) < points.size();
                }
                shape.faceValid[face] = valid;
                if (!valid) continue;
                for (int i = 0; i < n; ++i) {
                    const int a = indices[start + std::size_t(i)];
                    const int b = indices[start + std::size_t((i + 1) % n)];
                    const std::pair<int, int> key = std::minmax(a, b);
                    const auto [it, added] = edgeOf.try_emplace(key, shape.edges.size());
                    if (added) shape.edges.push_back(key);
                    shape.cornerEdges[start + std::size_t(i)] = it->second;
                }
            }
        }
    } else if (const UsdGeomCurves curves{prim}) {
        VtIntArray counts;
        if (curves.GetCurveVertexCountsAttr().Get(&counts, time)) {
            shape.curveCounts.assign(counts.begin(), counts.end());
            shape.curveStarts = starts(counts);
        }
    }
    return shape;
}

// --- ElementView ----------------------------------------------------------------------------

std::optional<GfVec2d> ElementView::project(const GfVec3d& world) const {
    const GfVec4d clip = GfVec4d(world[0], world[1], world[2], 1.0) * view * projection;
    if (clip[3] <= 1e-12) return std::nullopt;
    return GfVec2d(clip[0] / clip[3], clip[1] / clip[3]);
}

bool ElementView::facing(const GfVec3d& point, const GfVec3d& normal) const {
    const GfVec3d eyePoint = view.Transform(point);
    const GfVec3d eyeNormal = view.TransformDir(normal);
    // The eye looks down -z: towards it is +z for an orthographic view, back along the point for a
    // perspective one.
    if (orthographic()) return eyeNormal[2] > 0.0;
    return GfDot(eyeNormal, eyePoint) < 0.0;
}

double ElementView::pixelsPerUnit(const GfVec3d& point) const {
    const GfVec3d eyePoint = view.Transform(point);
    const GfMatrix4d toWorld = view.GetInverse();
    const std::optional<GfVec2d> a = project(point);
    const std::optional<GfVec2d> b = project(toWorld.Transform(eyePoint + GfVec3d(1.0, 0.0, 0.0)));
    if (!a || !b) return 0.0;
    return std::abs((*b)[0] - (*a)[0]) * 0.5 * pixels[0];
}

// --- Picking --------------------------------------------------------------------------------

std::optional<SurfaceHit> hitSurface(const ElementShape& shape, const GfRay& ray) {
    std::optional<SurfaceHit> best;
    for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
        if (!shape.faceValid[face]) continue;
        const std::size_t start = shape.faceStarts[face];
        const GfVec3d& first = shape.points[std::size_t(shape.faceIndices[start])];
        for (int i = 1; i + 1 < shape.faceCounts[face]; ++i) {
            const GfVec3d& b = shape.points[std::size_t(shape.faceIndices[start + std::size_t(i)])];
            const GfVec3d& c = shape.points[std::size_t(shape.faceIndices[start + std::size_t(i) + 1])];
            const std::optional<double> t = hitTriangle(ray, first, b, c);
            if (t && (!best || *t < best->distance)) best = SurfaceHit{face, ray.GetPoint(*t), *t};
        }
    }
    return best;
}

namespace {
// How far on screen, in pixels, a line between two world points is from `ndc`: the part of it in
// front of the camera. Nothing when none is.
std::optional<double> pixelsToLine(const ElementView& view, const GfVec2d& ndc, const GfVec3d& a, const GfVec3d& b) {
    constexpr double kInFront = 1e-9;
    const GfMatrix4d toClip = view.view * view.projection;
    GfVec4d from = GfVec4d(a[0], a[1], a[2], 1.0) * toClip;
    GfVec4d to = GfVec4d(b[0], b[1], b[2], 1.0) * toClip;
    if (from[3] < kInFront && to[3] < kInFront) return std::nullopt;
    if (from[3] < kInFront) from += (to - from) * ((kInFront - from[3]) / (to[3] - from[3]));
    if (to[3] < kInFront) to += (from - to) * ((kInFront - to[3]) / (from[3] - to[3]));
    const auto pixels = [&view](double x, double y) { return GfVec3d(x * 0.5 * view.pixels[0], y * 0.5 * view.pixels[1], 0.0); };
    return distanceToSegment(pixels(ndc[0], ndc[1]), pixels(from[0] / from[3], from[1] / from[3]), pixels(to[0] / to[3], to[1] / to[3]));
}

// How far on screen an element is from `ndc`, in pixels: an edge's or a curve's line, the middle
// or mark of any other.
std::optional<double> pixelsToElement(const ElementShape& shape, const std::string& domain, std::size_t element, const ElementView& view,
                                      const GfVec2d& ndc) {
    if (domain == kEdgesDomain) {
        const auto& [a, b] = shape.edges[element];
        return pixelsToLine(view, ndc, shape.points[std::size_t(a)], shape.points[std::size_t(b)]);
    }
    const std::optional<GfVec3d> centre = shape.centre(domain, element);
    if (!centre) return std::nullopt;
    if (domain == kCurvesDomain && shape.curveCounts[element] > 1) {
        std::optional<double> nearest;
        const std::size_t start = shape.curveStarts[element];
        for (std::size_t i = 1; i < std::size_t(shape.curveCounts[element]); ++i) {
            const std::optional<double> pixels = pixelsToLine(view, ndc, shape.points[start + i - 1], shape.points[start + i]);
            if (pixels && (!nearest || *pixels < *nearest)) nearest = pixels;
        }
        return nearest;
    }
    return pixelsToLine(view, ndc, *centre, *centre);
}
}  // namespace

std::optional<std::size_t> pickElement(const ElementShape& shape, const std::string& domain, const ElementView& view, const GfVec2d& ndc,
                                       const GfRay& ray, double tolerance) {
    const std::size_t count = shape.count(domain);
    if (count == 0) return std::nullopt;
    std::optional<std::size_t> best;
    double nearest = tolerance;
    const auto consider = [&](std::size_t element) {
        const std::optional<double> pixels = pixelsToElement(shape, domain, element, view, ndc);
        if (!pixels || *pixels > nearest) return;
        nearest = *pixels;
        best = element;
    };
    if (shape.isMesh()) {
        // On the surface, only what's on the face under the cursor: nothing behind it.
        if (const std::optional<SurfaceHit> hit = hitSurface(shape, ray)) {
            if (domain == kFacesDomain) return hit->face;
            for (int i = 0; i < shape.faceCounts[hit->face]; ++i) {
                const std::size_t corner = shape.faceStarts[hit->face] + std::size_t(i);
                consider(domain == kEdgesDomain    ? shape.cornerEdges[corner]
                         : domain == kPointsDomain ? std::size_t(shape.faceIndices[corner])
                                                   : corner);
            }
            return best;
        }
        if (domain == kFacesDomain) return std::nullopt;
    }
    for (std::size_t element = 0; element < count; ++element) consider(element);
    if (!best || !shape.isMesh()) return best;
    // Just off a mesh's outline: one on a face that faces the camera before one behind it.
    const std::optional<std::size_t> any = best;
    const std::vector<bool> visible = visibleElements(shape, domain, view, false);
    best.reset();
    nearest = tolerance;
    for (std::size_t element = 0; element < count; ++element) {
        if (visible[element]) consider(element);
    }
    return best ? best : any;
}

std::vector<std::size_t> elementsInRect(const ElementShape& shape, const std::string& domain, const ElementView& view, const GfVec2d& ndcMin,
                                        const GfVec2d& ndcMax, bool throughSurface) {
    std::vector<std::size_t> result;
    const std::size_t count = shape.count(domain);
    if (count == 0) return result;
    const std::vector<bool> visible = visibleElements(shape, domain, view, throughSurface);
    for (std::size_t element = 0; element < count; ++element) {
        if (!visible[element]) continue;
        const std::optional<GfVec3d> centre = shape.centre(domain, element);
        if (!centre) continue;
        const std::optional<GfVec2d> at = view.project(*centre);
        if (!at) continue;
        if ((*at)[0] >= ndcMin[0] && (*at)[0] <= ndcMax[0] && (*at)[1] >= ndcMin[1] && (*at)[1] <= ndcMax[1]) result.push_back(element);
    }
    return result;
}

double brushFalloff(BrushFalloff falloff, double distance, double radius) {
    if (radius <= 0.0 || distance > radius) return 0.0;
    const double x = 1.0 - distance / radius;
    switch (falloff) {
        case BrushFalloff::Smooth: return x * x * (3.0 - 2.0 * x);
        case BrushFalloff::Linear: return x;
        case BrushFalloff::Constant: return 1.0;
    }
    return x;
}

std::vector<std::pair<std::size_t, double>> brushElements(const ElementShape& shape, const std::string& domain, const ElementView& view,
                                                          const GfVec3d& centre, double radius, BrushFalloff falloff, bool throughSurface) {
    std::vector<std::pair<std::size_t, double>> result;
    const std::size_t count = shape.count(domain);
    if (count == 0 || radius <= 0.0) return result;
    const std::vector<bool> visible = visibleElements(shape, domain, view, throughSurface);
    for (std::size_t element = 0; element < count; ++element) {
        if (!visible[element]) continue;
        const std::optional<GfVec3d> at = shape.centre(domain, element);
        if (!at) continue;
        const double weight = brushFalloff(falloff, (*at - centre).GetLength(), radius);
        if (weight > 0.0) result.emplace_back(element, weight);
    }
    return result;
}

// --- Relations between domains ----------------------------------------------------------------

std::vector<std::vector<std::size_t>> elementNeighbours(const ElementShape& shape, const std::string& domain) {
    std::vector<std::vector<std::size_t>> neighbours(shape.count(domain));
    if (neighbours.empty()) return neighbours;
    const auto link = [&](std::size_t a, std::size_t b) {
        if (a == b) return;
        neighbours[a].push_back(b);
        neighbours[b].push_back(a);
    };
    if (domain == kPointsDomain && shape.isMesh()) {
        for (const auto& [a, b] : shape.edges) link(std::size_t(a), std::size_t(b));
    } else if (domain == kPointsDomain && !shape.curveCounts.empty()) {
        std::size_t start = 0;
        for (const int n : shape.curveCounts) {
            for (int i = 1; i < n && start + std::size_t(i) < shape.points.size(); ++i) link(start + std::size_t(i) - 1, start + std::size_t(i));
            start += std::size_t(std::max(n, 0));
        }
    } else if (domain == kFacesDomain) {
        std::vector<std::vector<std::size_t>> facesOfEdge(shape.edges.size());
        for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
            if (!shape.faceValid[face]) continue;
            for (int i = 0; i < shape.faceCounts[face]; ++i) facesOfEdge[shape.cornerEdges[shape.faceStarts[face] + std::size_t(i)]].push_back(face);
        }
        for (const std::vector<std::size_t>& faces : facesOfEdge) {
            for (std::size_t i = 0; i < faces.size(); ++i) {
                for (std::size_t j = i + 1; j < faces.size(); ++j) link(faces[i], faces[j]);
            }
        }
    } else if (domain == kCornersDomain) {
        std::vector<std::vector<std::size_t>> cornersOfPoint(shape.points.size());
        for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
            if (!shape.faceValid[face]) continue;
            const std::size_t start = shape.faceStarts[face];
            const int n = shape.faceCounts[face];
            for (int i = 0; i < n; ++i) {
                const std::size_t corner = start + std::size_t(i);
                cornersOfPoint[std::size_t(shape.faceIndices[corner])].push_back(corner);
                link(corner, start + std::size_t((i + 1) % n));
            }
        }
        for (const std::vector<std::size_t>& corners : cornersOfPoint) {
            for (std::size_t i = 0; i < corners.size(); ++i) {
                for (std::size_t j = i + 1; j < corners.size(); ++j) link(corners[i], corners[j]);
            }
        }
    }
    for (std::vector<std::size_t>& each : neighbours) sortUnique(each);
    return neighbours;
}

PrimvarElements convertElements(const ElementShape& shape, const PrimvarElements& elements, const std::string& domain) {
    PrimvarElements result{elements.prim, domain, {}};
    if (elements.domain == domain) {
        result.indices = elements.indices;
        return result;
    }
    if (!shape.isMesh() || shape.count(domain) == 0) return result;
    const std::size_t from = shape.count(elements.domain);
    std::vector<bool> picked(from, false);
    for (const std::size_t index : elements.indices) {
        if (index < from) picked[index] = true;
    }
    // Every corner of a valid face, with whether it's covered by what's picked.
    const auto cornerCovered = [&](std::size_t corner) {
        if (elements.domain == kPointsDomain) return bool(picked[std::size_t(shape.faceIndices[corner])]);
        if (elements.domain == kFacesDomain) return bool(picked[shape.faceOfCorner(corner)]);
        if (elements.domain == kCornersDomain) return bool(picked[corner]);
        return false;
    };
    std::vector<std::size_t>& out = result.indices;
    if (elements.domain == kEdgesDomain) {
        std::vector<bool> pointPicked(shape.points.size(), false);
        for (std::size_t edge = 0; edge < shape.edges.size(); ++edge) {
            if (!picked[edge]) continue;
            pointPicked[std::size_t(shape.edges[edge].first)] = true;
            pointPicked[std::size_t(shape.edges[edge].second)] = true;
        }
        for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
            if (!shape.faceValid[face]) continue;
            const std::size_t start = shape.faceStarts[face];
            const int n = shape.faceCounts[face];
            for (int i = 0; i < n; ++i) {
                const std::size_t corner = start + std::size_t(i);
                const std::size_t before = start + std::size_t((i + n - 1) % n);
                const bool onPicked = picked[shape.cornerEdges[corner]] || picked[shape.cornerEdges[before]];
                if (domain == kCornersDomain && onPicked) out.push_back(corner);
                if (domain == kFacesDomain && picked[shape.cornerEdges[corner]]) out.push_back(face);
            }
        }
        if (domain == kPointsDomain) {
            for (std::size_t point = 0; point < pointPicked.size(); ++point) {
                if (pointPicked[point]) out.push_back(point);
            }
        }
        sortUnique(out);
        return result;
    }
    if (domain == kPointsDomain) {
        for (std::size_t corner = 0; corner < shape.corners(); ++corner) {
            if (shape.faceValid[shape.faceOfCorner(corner)] && cornerCovered(corner)) out.push_back(std::size_t(shape.faceIndices[corner]));
        }
    } else if (domain == kCornersDomain) {
        for (std::size_t corner = 0; corner < shape.corners(); ++corner) {
            if (shape.faceValid[shape.faceOfCorner(corner)] && cornerCovered(corner)) out.push_back(corner);
        }
    } else if (domain == kFacesDomain) {
        // A face whose corners are all covered: from points, every point; from corners, every
        // corner.
        for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
            if (!shape.faceValid[face]) continue;
            bool all = true;
            for (int i = 0; all && i < shape.faceCounts[face]; ++i) all = cornerCovered(shape.faceStarts[face] + std::size_t(i));
            if (all) out.push_back(face);
        }
    } else if (domain == kEdgesDomain) {
        // An edge whose both ends are covered in a face that has it.
        for (std::size_t face = 0; face < shape.faceCounts.size(); ++face) {
            if (!shape.faceValid[face]) continue;
            const std::size_t start = shape.faceStarts[face];
            const int n = shape.faceCounts[face];
            for (int i = 0; i < n; ++i) {
                const std::size_t corner = start + std::size_t(i);
                const std::size_t next = start + std::size_t((i + 1) % n);
                if (cornerCovered(corner) && cornerCovered(next)) out.push_back(shape.cornerEdges[corner]);
            }
        }
    }
    sortUnique(out);
    return result;
}

std::string domainOfInterpolation(const ElementShape& shape, const TfToken& interpolation) {
    if (shape.instances) return interpolation == UsdGeomTokens->constant ? std::string() : std::string(kInstancesDomain);
    if (interpolation == UsdGeomTokens->vertex) return kPointsDomain;
    if (shape.isMesh()) {
        if (interpolation == UsdGeomTokens->varying) return kPointsDomain;
        if (interpolation == UsdGeomTokens->uniform) return kFacesDomain;
        if (interpolation == UsdGeomTokens->faceVarying) return kCornersDomain;
        return {};
    }
    if (!shape.curveCounts.empty()) return interpolation == UsdGeomTokens->uniform ? std::string(kCurvesDomain) : std::string();
    // A Points prim: varying and faceVarying are per point.
    if (interpolation == UsdGeomTokens->varying || interpolation == UsdGeomTokens->faceVarying) return kPointsDomain;
    return {};
}

}  // namespace usdcc::usd
