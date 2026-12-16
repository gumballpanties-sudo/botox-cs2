#include "physics_mesh.h"

namespace
{
	using namespace PhysicsMesh;

	struct Node // RnNode_t
	{
		float Min[3];
		uint32_t Children; // the two top bits: the axis, 3 = a leaf; else the distance to the right child / the triangle count
		float Max[3];
		uint32_t Triangles;
	};
	static_assert(sizeof(Node) == 0x20);

	struct MeshData
	{
		int NodeCount = 0;
		int VertexCount = 0;
		int TriangleCount = 0;
		uintptr_t Nodes = 0;
		uintptr_t Vertices = 0;
		uintptr_t Triangles = 0;
	};

	bool ReadMesh(uintptr_t mesh, MeshData& out)
	{
		return SafeRead(mesh + 0x18, out.NodeCount) && SafeRead(mesh + 0x20, out.Nodes) &&
			SafeRead(mesh + 0x30, out.VertexCount) && SafeRead(mesh + 0x38, out.Vertices) &&
			SafeRead(mesh + 0x48, out.TriangleCount) && SafeRead(mesh + 0x50, out.Triangles) &&
			out.NodeCount > 0 && out.NodeCount < 0x1000000 && out.VertexCount > 2 && out.VertexCount < 0x1000000 &&
			out.TriangleCount > 0 && out.TriangleCount < 0x1000000 && out.Nodes > 0x10000 && out.Vertices > 0x10000 && out.Triangles > 0x10000;
	}

	// an object of vphysics2.dll: its vtable is in there
	bool IsPhysicsObject(uintptr_t object)
	{
		static uintptr_t begin = 0, end = 0;
		if (!begin)
		{
			const uintptr_t module = reinterpret_cast<uintptr_t>(GetModuleHandleA("vphysics2.dll"));
			if (!module)
				return false;

			IMAGE_DOS_HEADER dos{};
			IMAGE_NT_HEADERS64 nt{};
			if (!SafeRead(module, dos) || !SafeRead(module + dos.e_lfanew, nt))
				return false;

			end = module + nt.OptionalHeader.SizeOfImage;
			begin = module;
		}

		uintptr_t vtable = 0;
		return SafeRead(object, vtable) && vtable >= begin && vtable < end;
	}

	bool Touches(const Node& node, const Slab& slab)
	{
		const float normal[3] = { slab.Normal.x, slab.Normal.y, slab.Normal.z };
		double middle = -slab.Plane, reach = slab.Half;
		for (int k = 0; k < 3; ++k)
		{
			middle += normal[k] * 0.5 * (static_cast<double>(node.Min[k]) + node.Max[k]);
			reach += std::fabs(normal[k]) * 0.5 * (static_cast<double>(node.Max[k]) - node.Min[k]);
		}
		return std::fabs(middle) <= reach;
	}
}

namespace PhysicsMesh
{
	bool SafeCopy(void* to, uintptr_t from, size_t size)
	{
		if (from < 0x10000)
			return false;

		__try
		{
			memcpy(to, reinterpret_cast<const void*>(from), size);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	void PoseOf(const CGameTrace& hit, float position[3], float rotation[4])
	{
		const uintptr_t trace = reinterpret_cast<uintptr_t>(&hit);
		memcpy(position, reinterpret_cast<const void*>(trace + 0x30), sizeof(float) * 3);
		memcpy(rotation, reinterpret_cast<const void*>(trace + 0x40), sizeof(float) * 4);
	}

	uintptr_t ShapeMesh(const CGameTrace& hit)
	{
		const uintptr_t shape = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(&hit) + 0x20);

		uintptr_t inner = 0, mesh = 0;
		uint32_t type = 0;
		bool scaled = false;
		if (!IsPhysicsObject(shape) || !SafeRead(shape + 8, inner) || !IsPhysicsObject(inner) || !SafeRead(inner + 0x18, type) || type != 3 ||
			!SafeRead(inner + 0xd1, scaled) || scaled || !SafeRead(inner + 0xc8, mesh))
			return 0;

		MeshData data;
		return ReadMesh(mesh, data) ? mesh : 0;
	}

	uintptr_t MeshOf(const CGameTrace& hit)
	{
		float position[3], rotation[4];
		PoseOf(hit, position, rotation);
		if (std::fabs(position[0]) > 0.001f || std::fabs(position[1]) > 0.001f || std::fabs(position[2]) > 0.001f ||
			std::fabs(rotation[0]) > 0.0001f || std::fabs(rotation[1]) > 0.0001f || std::fabs(rotation[2]) > 0.0001f)
			return 0;

		return ShapeMesh(hit);
	}

	static bool Walk(uintptr_t address, const Vector3D& lowest, const Vector3D& highest, const Slab* pSlab, const std::function<bool(int index, const Vector3D corners[3])>& visit)
	{
		MeshData mesh;
		if (!ReadMesh(address, mesh))
			return false;

		std::vector<int> stack;
		stack.reserve(64);
		stack.push_back(0);

		int visited = 0;
		while (!stack.empty() && visited < 60000)
		{
			const int index = stack.back();
			stack.pop_back();
			++visited;

			Node node;
			if (index < 0 || index >= mesh.NodeCount || !SafeRead(mesh.Nodes + static_cast<uintptr_t>(index) * sizeof(Node), node))
				continue;

			if (node.Min[0] > highest.x || node.Max[0] < lowest.x || node.Min[1] > highest.y || node.Max[1] < lowest.y ||
				node.Min[2] > highest.z || node.Max[2] < lowest.z || (pSlab && !Touches(node, *pSlab)))
				continue;

			const uint32_t low = node.Children & 0x3fffffff;
			if (node.Children >> 30 != 3)
			{
				stack.push_back(index + static_cast<int>(low));
				stack.push_back(index + 1);
				continue;
			}

			for (uint32_t i = 0; i < low && i < 256; ++i)
			{
				const uint32_t triangle = node.Triangles + i;
				if (triangle >= static_cast<uint32_t>(mesh.TriangleCount))
					break;

				int vertices[3];
				if (!SafeCopy(vertices, mesh.Triangles + static_cast<uintptr_t>(triangle) * sizeof(vertices), sizeof(vertices)))
					break;

				Vector3D corners[3];
				bool ok = true;
				for (int k = 0; k < 3 && ok; ++k)
				{
					float point[3];
					ok = vertices[k] >= 0 && vertices[k] < mesh.VertexCount &&
						SafeCopy(point, mesh.Vertices + static_cast<uintptr_t>(vertices[k]) * sizeof(point), sizeof(point));
					if (ok)
						corners[k] = Vector3D(point[0], point[1], point[2]);
				}

				if (ok && !visit(static_cast<int>(triangle), corners))
					return true;
			}
		}

		return true;
	}

	bool ForTriangles(uintptr_t address, const Vector3D& lowest, const Vector3D& highest, const std::function<bool(int index, const Vector3D corners[3])>& visit)
	{
		return Walk(address, lowest, highest, nullptr, visit);
	}

	bool ForTriangles(uintptr_t address, const Vector3D& lowest, const Vector3D& highest, const Slab& slab, const std::function<bool(int index, const Vector3D corners[3])>& visit)
	{
		return Walk(address, lowest, highest, &slab, visit);
	}
}
