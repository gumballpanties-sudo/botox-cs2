#include "wall_rows.h"

using namespace PhysicsMesh;
using namespace SolacePort;

namespace
{
	// 0x1804a7910: a point turned by a unit quaternion and moved
	struct Pose
	{
		bool Identity = true;
		double Position[3]{};
		double Rotation[4]{ 0.0, 0.0, 0.0, 1.0 };

		static void Turn(const double q[4], const double v[3], double out[3])
		{
			const double tx = 2.0 * (q[1] * v[2] - q[2] * v[1]);
			const double ty = 2.0 * (q[2] * v[0] - q[0] * v[2]);
			const double tz = 2.0 * (q[0] * v[1] - q[1] * v[0]);
			out[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
			out[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
			out[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
		}

		Vector3D ToWorld(const Vector3D& point) const
		{
			if (Identity)
				return point;
			const double v[3] = { point.x, point.y, point.z };
			double out[3];
			Turn(Rotation, v, out);
			return Vector3D(static_cast<float>(out[0] + Position[0]), static_cast<float>(out[1] + Position[1]), static_cast<float>(out[2] + Position[2]));
		}

		Vector3D ToLocal(const Vector3D& point) const
		{
			if (Identity)
				return point;
			const double v[3] = { point.x - Position[0], point.y - Position[1], point.z - Position[2] };
			const double back[4] = { -Rotation[0], -Rotation[1], -Rotation[2], Rotation[3] };
			double out[3];
			Turn(back, v, out);
			return Vector3D(static_cast<float>(out[0]), static_cast<float>(out[1]), static_cast<float>(out[2]));
		}
	};

	// the region (a slab of the wall) as a box in the mesh's space
	void LocalBox(const WallRows::Query& query, const Pose& pose, double depth, Vector3D& lowest, Vector3D& highest)
	{
		lowest = Vector3D(FLT_MAX, FLT_MAX, FLT_MAX);
		highest = Vector3D(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (int i = 0; i < 8; ++i)
		{
			const double across = query.Plane + ((i & 1) ? depth : -depth);
			const double along = (i & 2) ? query.AlongMax : query.AlongMin;
			const Vector3D corner = pose.ToLocal(Vector3D(static_cast<float>(across * query.NormalX + along * query.TangentX),
				static_cast<float>(across * query.NormalY + along * query.TangentY), (i & 4) ? query.ZMax : query.ZMin));
			lowest = Vector3D((std::min)(lowest.x, corner.x), (std::min)(lowest.y, corner.y), (std::min)(lowest.z, corner.z));
			highest = Vector3D((std::max)(highest.x, corner.x), (std::max)(highest.y, corner.y), (std::max)(highest.z, corner.z));
		}
	}

	bool Faces(const WallRows::Query& query, const Vector3D corners[3])
	{
		const Vector3D normal = Cross(Sub(corners[1], corners[0]), Sub(corners[2], corners[0]));
		const float size = Length(normal);
		return size > 1e-06f && 0.98f <= (normal.x * query.NormalX + normal.y * query.NormalY) / size;
	}

	double Across(const WallRows::Query& query, const Vector3D& point)
	{
		return static_cast<double>(point.x) * static_cast<double>(query.NormalX) + static_cast<double>(point.y) * static_cast<double>(query.NormalY);
	}

	// 0x1804ee540: a triangle of the mesh is on the face under this pose
	bool PoseFits(const WallRows::Query& query, const WallRows::Query::Hit& hit, const Pose& pose)
	{
		Vector3D lowest, highest;
		LocalBox(query, pose, 0.1, lowest, highest);

		bool fits = false;
		ForTriangles(hit.Mesh, lowest, highest, [&](int, const Vector3D local[3]) -> bool
			{
				const Vector3D corners[3] = { pose.ToWorld(local[0]), pose.ToWorld(local[1]), pose.ToWorld(local[2]) };
				if (!Faces(query, corners))
					return true;

				for (int i = 0; i < 3; ++i)
					if (!(std::fabs(Across(query, corners[i]) - hit.Plane) < 0.05))
						return true;

				fits = true;
				return false;
			});
		return fits;
	}

	WallRows::Row* RowAt(WallRows::Region& region, float z)
	{
		for (int i = 0; i < region.RowCount; ++i)
			if (std::fabs(region.Rows[i].Z - z) < 0.05f)
				return &region.Rows[i];
		return nullptr;
	}

	// the level edges that a triangle hangs from
	void AddRows(WallRows::Region& region)
	{
		for (int t = 0; t < region.TriangleCount; ++t)
		{
			const WallRows::Triangle& triangle = region.Triangles[t];
			for (int k = 0; k < 3; ++k)
			{
				const Vector3D& a = triangle.Corners[k];
				const Vector3D& b = triangle.Corners[(k + 1) % 3];
				const Vector3D& third = triangle.Corners[(k + 2) % 3];
				if (!(std::fabs(a.z - b.z) < 0.05f) || !(Length(Sub(a, b)) >= 0.5f) || !(third.z < a.z))
					continue;

				WallRows::Row* pRow = RowAt(region, (a.z + b.z) * 0.5f);
				if (!pRow)
				{
					if (region.RowCount >= WallRows::MAX_ROWS)
						continue;
					pRow = &region.Rows[region.RowCount++];
					*pRow = WallRows::Row{};
					pRow->Z = (a.z + b.z) * 0.5f;
				}

				++((triangle.Open & (1 << k)) ? pRow->Open : pRow->Welded);
			}
		}
	}
}

namespace WallRows
{
	void Query::Add(const CGameTrace& trace, double plane, double)
	{
		const uintptr_t shape = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(&trace) + 0x20);
		if (!shape)
		{
			++Misses;
			return;
		}

		if (HitCount >= MAX_HITS)
			return;

		for (int i = 0; i < HitCount; ++i)
			if (Hits[i].Shape == shape)
				return;

		Hit& hit = Hits[HitCount++];
		hit.Shape = shape;
		hit.Mesh = ShapeMesh(trace);
		hit.Plane = plane;
		PoseOf(trace, hit.Position, hit.Rotation);
	}

	bool Read(const Query& query, Region& out)
	{
		out.TriangleCount = 0;
		out.RowCount = 0;
		out.Shapes = 0;
		out.ZMin = query.ZMin;
		out.ZMax = query.ZMax;
		out.AlongMin = query.AlongMin;
		out.AlongMax = query.AlongMax;

		for (int h = 0; h < query.HitCount; ++h)
		{
			const Query::Hit& hit = query.Hits[h];
			if (!hit.Mesh)
				continue;

			// the trace's pose, or where the mesh was built
			Pose pose;
			const double norm = static_cast<double>(hit.Rotation[0]) * hit.Rotation[0] + static_cast<double>(hit.Rotation[1]) * hit.Rotation[1] +
				static_cast<double>(hit.Rotation[2]) * hit.Rotation[2] + static_cast<double>(hit.Rotation[3]) * hit.Rotation[3];
			bool fits = false;
			if (std::isfinite(norm) && std::fabs(norm - 1.0) < 0.01)
			{
				for (int i = 0; i < 3; ++i)
					pose.Position[i] = hit.Position[i];
				for (int i = 0; i < 4; ++i)
					pose.Rotation[i] = hit.Rotation[i];
				pose.Identity = pose.Position[0] == 0.0 && pose.Position[1] == 0.0 && pose.Position[2] == 0.0 &&
					pose.Rotation[0] == 0.0 && pose.Rotation[1] == 0.0 && pose.Rotation[2] == 0.0;
				fits = PoseFits(query, hit, pose);
			}

			if (!fits)
			{
				pose = Pose{};
				fits = PoseFits(query, hit, pose);
			}

			if (!fits)
				continue;

			++out.Shapes;

			// 0x1804fe310
			Vector3D lowest, highest;
			LocalBox(query, pose, 2.0, lowest, highest);
			ForTriangles(hit.Mesh, lowest, highest, [&](int, const Vector3D local[3]) -> bool
				{
					const Vector3D corners[3] = { pose.ToWorld(local[0]), pose.ToWorld(local[1]), pose.ToWorld(local[2]) };
					if (!Faces(query, corners))
						return true;

					double alongMin = DBL_MAX, alongMax = -DBL_MAX;
					float zMin = FLT_MAX, zMax = -FLT_MAX;
					for (int i = 0; i < 3; ++i)
					{
						if (2.0 < std::fabs(Across(query, corners[i]) - query.Plane))
							return true;

						const double along = static_cast<double>(corners[i].x) * static_cast<double>(query.TangentX) + static_cast<double>(corners[i].y) * static_cast<double>(query.TangentY);
						alongMin = (std::min)(alongMin, along);
						alongMax = (std::max)(alongMax, along);
						zMin = (std::min)(zMin, corners[i].z);
						zMax = (std::max)(zMax, corners[i].z);
					}

					if (zMax < query.ZMin || query.ZMax < zMin || alongMax < query.AlongMin || query.AlongMax < alongMin)
						return true;

					if (out.TriangleCount >= MAX_TRIANGLES)
						return false;

					Triangle& triangle = out.Triangles[out.TriangleCount++];
					for (int i = 0; i < 3; ++i)
						triangle.Corners[i] = corners[i];
					triangle.Open = 7;
					return true;
				});
		}

		if (out.Shapes == 0)
			return false;

		AddRows(out);

		// the corners that are on a row
		for (int t = 0; t < out.TriangleCount; ++t)
		{
			for (const Vector3D& corner : out.Triangles[t].Corners)
			{
				Row* pRow = RowAt(out, corner.z);
				if (!pRow)
					continue;

				const float along = query.TangentX * corner.x + query.TangentY * corner.y;
				bool known = false;
				for (int i = 0; i < pRow->VertexCount; ++i)
					known = known || std::fabs(pRow->Vertices[i] - along) < 0.25f;
				if (!known && pRow->VertexCount < MAX_VERTICES)
					pRow->Vertices[pRow->VertexCount++] = along;
			}
		}

		for (int i = 0; i < out.RowCount; ++i)
			std::sort(out.Rows[i].Vertices, out.Rows[i].Vertices + out.Rows[i].VertexCount);
		std::sort(out.Rows, out.Rows + out.RowCount, [](const Row& a, const Row& b) { return a.Z > b.Z; });
		return true;
	}
}
