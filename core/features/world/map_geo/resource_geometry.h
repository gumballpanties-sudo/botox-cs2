#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

/* Mori CMapVisuals resource_geometry 1:1 ( ladder catalog dropped: botox fireman has its own geometry ).
   cpu only collision data; the loading worker owns a mutable Geometry until it publishes shared_ptr< const Geometry > */
namespace n_vp_mapgeo
{
	struct Vec3 { float x{}, y{}, z{}; };

	enum SurfaceFlags : uint32_t
	{
		Solid = 1u << 0,
		PlayerClip = 1u << 1,
		Other = 1u << 2,
		Approximation = 1u << 3
	};

	struct Triangle
	{
		uint32_t a{}, b{}, c{};
		uint32_t shapeId{};
		uint32_t attributeIndex{};
		uint32_t flags{};
		uint32_t surfacePropertyIndex{};
	};

	enum class ShapeKind : uint8_t { Hull, Mesh, Sphere, Capsule };
	struct Shape
	{
		uint32_t firstTriangle{}, triangleCount{}, attributeIndex{};
		uint32_t flags{};
		ShapeKind kind{};
		uint32_t nativeFlags{}, debugFlags{}, surfacePropertyIndex{}, partIndex{};
	};

	struct CollisionAttribute
	{
		std::string collisionGroup;
		uint32_t collisionGroupHash{};
		std::vector<std::string> interactAs, interactExclude, interactWith;
		std::vector<uint32_t> interactAsHashes, interactExcludeHashes, interactWithHashes;
		std::vector<std::string> detailLayers;
		std::vector<uint32_t> detailLayerHashes;
		uint32_t includeDetailLayerCount{};
		uint32_t flags{};
	};

	struct DecodeStatistics
	{
		uint32_t hulls{}, meshes{}, spheres{}, capsules{};
		uint32_t ignoredShapes{}, degenerateTriangles{};
		uint32_t kv3Version{}, compressionMethod{};
	};

	struct Geometry
	{
		std::vector<Vec3> vertices;
		std::vector<Triangle> triangles;
		std::vector<Shape> shapes;
		std::vector<CollisionAttribute> attributes;
		std::vector<uint32_t> surfacePropertyHashes;
		Vec3 boundsMin{}, boundsMax{};
		DecodeStatistics statistics;
	};

	/* compiled Source 2 resource PHYS ( or physics DATA ), binary KV3 v2-v5. one decoding thread at a time ( worker only ) */
	bool DecodeResourceGeometry(const uint8_t* data, size_t size, Geometry& output,
		std::string& error, const std::atomic_bool* cancel = nullptr);

	/* model DATA m_refPhysicsData paths, validated + suffixed _c; no files opened */
	bool FindPhysicsDependencies(const uint8_t* data, size_t size,
		std::vector<std::string>& paths, std::string& error,
		const std::atomic_bool* cancel = nullptr);
}
