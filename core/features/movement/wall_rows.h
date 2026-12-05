#pragma once

// The level seams of the wall a player falls along (solace's 0x1804dd8ad .. 0x1804dfa18): the wall's triangles near the path and
// the heights at which a triangle of it ends.

#include "physics_mesh.h"

namespace WallRows
{
	constexpr int MAX_TRIANGLES = 160;
	constexpr int MAX_ROWS = 24;
	constexpr int MAX_VERTICES = 12;
	constexpr int MAX_HITS = 4;

	struct Triangle
	{
		Vector3D Corners[3];
		uint8_t Open = 7; // edges without a neighbour (the maps' meshes have none)
	};

	struct Row
	{
		float Z = 0.f;
		float Vertices[MAX_VERTICES]{}; // along the wall
		int VertexCount = 0;
		int Open = 0;
		int Welded = 0;
		bool Crossed = false;
	};

	struct Region
	{
		Triangle Triangles[MAX_TRIANGLES];
		int TriangleCount = 0;
		Row Rows[MAX_ROWS];             // the highest first
		int RowCount = 0;
		int Shapes = 0;                 // shapes with triangles on the face
		float ZMin = 0.f, ZMax = 0.f;
		double AlongMin = 0.0, AlongMax = 0.0;
	};

	// where to read it
	struct Query
	{
		float NormalX = 0.f, NormalY = 0.f;
		float TangentX = 0.f, TangentY = 0.f;
		double Plane = 0.0;             // normal . a point of the face
		double AlongMin = 0.0, AlongMax = 0.0;
		float ZMin = 0.f, ZMax = 0.f;

		struct Hit
		{
			uintptr_t Shape = 0;
			uintptr_t Mesh = 0;
			float Position[3]{};
			float Rotation[4]{};
			double Plane = 0.0;
		};

		Hit Hits[MAX_HITS];
		int HitCount = 0;
		int Misses = 0;

		// 0x1804ed720: a shape that was hit, once
		void Add(const CGameTrace& trace, double plane, double along);
	};

	bool Read(const Query& query, Region& out);
}
