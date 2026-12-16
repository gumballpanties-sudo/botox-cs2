#pragma once

// The collision mesh of the map a trace hit, read from vphysics2.dll's memory (RnMesh_t: nodes, vertices, triangles). Used by the
// risebug's edges (wall_edges) and the head surf's lips (head_lips).

#include "trick_plan.h"

#include <functional>

namespace PhysicsMesh
{
	bool SafeCopy(void* to, uintptr_t from, size_t size);

	template <typename T>
	bool SafeRead(uintptr_t from, T& out)
	{
		return SafeCopy(&out, from, sizeof(T));
	}

	// the mesh a trace hit, wherever it stands (a pose may go with it): trace +0x20 IPhysicsShape, +8 its CRnShape, +0x18 the
	// type (3 = mesh), +0xC8 the RnMesh_t. 0: no mesh, or a scaled one.
	uintptr_t ShapeMesh(const CGameTrace& hit);

	// the same, only of what stands where it was built (the map): no transform
	uintptr_t MeshOf(const CGameTrace& hit);

	// where the trace says the shape is: position (3) and rotation (a quaternion)
	void PoseOf(const CGameTrace& hit, float position[3], float rotation[4]);

	// every triangle of the leaves that meet the box, in the mesh's order. The callback returns false to stop. False: not readable.
	bool ForTriangles(uintptr_t mesh, const Vector3D& lowest, const Vector3D& highest, const std::function<bool(int index, const Vector3D corners[3])>& visit);

	// only leaves within Half of the plane (Normal . point = Plane) too: the box around a wall at an angle holds the whole area
	struct Slab
	{
		Vector3D Normal;
		double Plane = 0.0;
		double Half = 0.0;
	};
	bool ForTriangles(uintptr_t mesh, const Vector3D& lowest, const Vector3D& highest, const Slab& slab, const std::function<bool(int index, const Vector3D corners[3])>& visit);

	inline float Dot(const Vector3D& a, const Vector3D& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	inline Vector3D Cross(const Vector3D& a, const Vector3D& b)
	{
		return Vector3D(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
	}

	inline Vector3D Add(const Vector3D& a, const Vector3D& b, float scale)
	{
		return Vector3D(a.x + b.x * scale, a.y + b.y * scale, a.z + b.z * scale);
	}

	inline Vector3D Sub(const Vector3D& a, const Vector3D& b)
	{
		return Vector3D(a.x - b.x, a.y - b.y, a.z - b.z);
	}

	inline float Length(const Vector3D& a)
	{
		return std::sqrt(Dot(a, a));
	}
}
