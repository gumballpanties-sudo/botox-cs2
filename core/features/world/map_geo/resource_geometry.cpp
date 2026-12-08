#include "resource_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <stdexcept>
#include <string_view>
#include "zstd/zstd.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
// Mori CMapVisuals decoder 1:1. KV3 layout per ValveResourceFormat BinaryKV3 + RubikonPhysics/Shapes (MIT).
namespace n_vp_mapgeo
{
	namespace
	{
        constexpr size_t MaxDecodedBytes = 256u * 1024u * 1024u;
        constexpr size_t MaxNodes = 2'000'000;
        constexpr size_t MaxVertices = 8'000'000;
        constexpr size_t MaxTriangles = 4'000'000;
        // worker thread only ( botox dll rule: no TLS )
        const std::atomic_bool* cancellation = nullptr;
        unsigned failureLine = 0;
        bool Cancelled() { return cancellation && cancellation->load(std::memory_order_relaxed); }
        bool Fail(unsigned line) { if (!failureLine) failureLine = line; return false; }

        struct Kv3Node_t
        {
            uint8_t type{};
            bool b{};
            int64_t i{};
            double d{};
            std::string_view s;
            const uint8_t* blob{};
            size_t blobSize{};
            std::vector<Kv3Node_t> kids;
            std::vector<std::string_view> names;
            const Kv3Node_t* Get(std::string_view name) const;
        };
        struct Kv3Doc_t
        {
            std::vector<uint8_t> buffer1, buffer2, blobs;
            Kv3Node_t root;
        };
		template<typename T>
		auto Load( const uint8_t* p ) -> T
		{
			T Value;
			std::memcpy( &Value , p , sizeof( T ) );
			return Value;
		}
		auto ZstdDecompress( uint8_t* pDst , size_t nDst , const uint8_t* pSrc , size_t nSrc ) -> bool
		{
            if (Cancelled()) return Fail(__LINE__);
            if (!nDst && !nSrc) return true;
            std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(), &ZSTD_freeDCtx);
            if (!ctx || ZSTD_isError(ZSTD_DCtx_setParameter(ctx.get(), ZSTD_d_windowLogMax, 28))) return Fail(__LINE__);
            ZSTD_inBuffer input{pSrc, nSrc, 0};
            size_t written = 0, remaining = 1;
            uint8_t excess{};
            while (input.pos < input.size || remaining)
            {
                if (Cancelled()) return Fail(__LINE__);
                const size_t capacity = std::min<size_t>(256 * 1024, nDst - written);
                ZSTD_outBuffer output{capacity ? pDst + written : &excess, capacity ? capacity : 1, 0};
                const size_t before = input.pos;
                remaining = ZSTD_decompressStream(ctx.get(), &output, &input);
                if (ZSTD_isError(remaining) || (!capacity && output.pos) || (before == input.pos && !output.pos)) return Fail(__LINE__);
                written += output.pos;
            }
            return written == nDst;
		}
		auto Lz4Block( const uint8_t* pSrc , size_t nSrc , uint8_t* pDst , size_t nDst , size_t nPos , size_t* pEnd ) -> bool
		{
			size_t i = 0;
			while ( i < nSrc )
			{
                if (Cancelled()) return Fail(__LINE__);
				const uint8_t Token = pSrc[i++];
				size_t nLiteral = Token >> 4;
				if ( nLiteral == 15 )
				{
					uint8_t b;
					do
					{
						if ( i >= nSrc )
							return Fail(__LINE__);

						b = pSrc[i++];
						nLiteral += b;
					} while ( b == 0xFF );
				}

				if ( i + nLiteral > nSrc || nPos + nLiteral > nDst )
					return Fail(__LINE__);

				std::memcpy( pDst + nPos , pSrc + i , nLiteral );
				i += nLiteral;
				nPos += nLiteral;
				if ( i == nSrc )
					break;

				if ( i + 2 > nSrc )
					return Fail(__LINE__);

				const size_t nOffset = Load<uint16_t>( pSrc + i );
				i += 2;
				size_t nMatch = Token & 0xF;
				if ( nMatch == 15 )
				{
					uint8_t b;
					do
					{
						if ( i >= nSrc )
							return Fail(__LINE__);

						b = pSrc[i++];
						nMatch += b;
					} while ( b == 0xFF );
				}

				nMatch += 4;
				if ( !nOffset || nOffset > nPos || nPos + nMatch > nDst )
					return Fail(__LINE__);

				for ( size_t k = 0; k < nMatch; ++k )
					pDst[nPos + k] = pDst[nPos + k - nOffset];

				nPos += nMatch;
			}

			*pEnd = nPos;
			return true;
		}
		auto Decompress( uint32_t nMethod , const uint8_t* pSrc , size_t nSrc , std::vector<uint8_t>* pOut , size_t nSize ) -> bool
		{
            if (nSize > MaxDecodedBytes || Cancelled()) return Fail(__LINE__);
			pOut->assign( nSize , 0 );
			if ( nMethod == 0 )
			{
				if ( nSrc < nSize )
					return Fail(__LINE__);

				std::memcpy( pOut->data() , pSrc , nSize );
				return true;
			}

			if ( nMethod == 1 )
			{
				size_t nEnd = 0;
				return Lz4Block( pSrc , nSrc , pOut->data() , nSize , 0 , &nEnd ) && nEnd == nSize;
			}

			return ZstdDecompress( pOut->data() , nSize , pSrc , nSrc );
		}

		struct Stream_t
		{
			const uint8_t* p = nullptr;
			size_t n = 0;

			auto Take( size_t k , const uint8_t** ppOut ) -> bool
			{
				if ( n < k )
					return Fail(__LINE__);

				*ppOut = p;
				p += k;
				n -= k;
				return true;
			}

			template<typename T>
			auto Read( T* pOut ) -> bool
			{
				const uint8_t* q;
				if ( !Take( sizeof( T ) , &q ) )
					return Fail(__LINE__);

				*pOut = Load<T>( q );
				return true;
			}
		};
		struct Streams_t
		{
			Stream_t s[4];
		};

		auto MakeStreams( const uint8_t* pBuf , size_t nBuf , size_t* pPos , size_t n1 , size_t n2 , size_t n4 , size_t n8 , bool bAlignEnd , Streams_t* pOut ) -> bool
		{
			size_t nPos = *pPos;
			auto Section = [&]( Stream_t& S , size_t nAlign , size_t nBytes ) -> bool
			{
				nPos = ( nPos + nAlign - 1 ) & ~( nAlign - 1 );
				if ( nPos + nBytes > nBuf )
					return Fail(__LINE__);

				S.p = pBuf + nPos;
				S.n = nBytes;
				nPos += nBytes;
				return true;
			};

			*pOut = Streams_t{};
			if ( n1 && !Section( pOut->s[0] , 1 , n1 ) )
				return Fail(__LINE__);

			if ( n2 && !Section( pOut->s[1] , 2 , 2 * n2 ) )
				return Fail(__LINE__);

			if ( n4 && !Section( pOut->s[2] , 4 , 4 * n4 ) )
				return Fail(__LINE__);

			if ( n8 )
			{
				if ( !Section( pOut->s[3] , 8 , 8 * n8 ) )
					return Fail(__LINE__);
			}
			else if ( bAlignEnd )
			{
				nPos = ( nPos + 7 ) & ~size_t( 7 );
			}

			*pPos = nPos;
			return true;
		}
		struct Kv3Reader_t
		{
            size_t nodes = 0;
			int version = 0;
			Stream_t types;
			Stream_t objectLengths;
			Stream_t blobData;
			Stream_t blobLengths;
			std::vector<std::string_view> strings;
			Streams_t values;
			Streams_t aux;
			auto Type( uint8_t* pOut ) -> bool
			{
				uint8_t t;
				if ( !types.Read( &t ) )
					return Fail(__LINE__);

				if ( t & 0x80 )
				{
					uint8_t Flags;
					if ( !types.Read( &Flags ) )
						return Fail(__LINE__);
				}
                if (version >= 3 && (t & 0x40))
                {
                    uint8_t extra;
                    if (!types.Read(&extra)) return Fail(__LINE__);
                }
                t &= version >= 3 ? 63 : 127;

				*pOut = t;
				return true;
			}

			auto String( int32_t nId , std::string_view* pOut ) -> bool
			{
				if ( nId == -1 )
				{
					*pOut = {};
					return true;
				}

				if ( nId < 0 || static_cast<size_t>( nId ) >= strings.size() )
					return Fail(__LINE__);

				*pOut = strings[nId];
				return true;
			}
			auto Node( uint8_t t , Kv3Node_t* n , int nDepth, Streams_t* lane = nullptr ) -> bool
			{
				if ( nDepth > 64 || ++nodes > MaxNodes || Cancelled() )
					return Fail(__LINE__);

				Stream_t* s = lane ? lane->s : values.s;
				switch ( t )
				{
				case 1:
					return true;
				case 2:
				{
					uint8_t b;
					if ( !s[0].Read( &b ) )
						return Fail(__LINE__);

					n->type = 1;
					n->b = b == 1;
					return true;
				}
				case 3:
				case 4:
					n->type = 2;
					return s[3].Read( &n->i );
				case 5:
					n->type = 3;
					return s[3].Read( &n->d );
				case 6:
				{
					int32_t nId;
					n->type = 4;
					return values.s[2].Read( &nId ) && String( nId , &n->s );
				}
				case 7:
				{
					n->type = 5;
					int32_t nLen;
					const uint8_t* q;
					if ( version >= 2 )
					{
						if ( !blobLengths.Read( &nLen ) || static_cast<uint32_t>( nLen ) > 0x40000000 || !blobData.Take( nLen , &q ) )
							return Fail(__LINE__);
					}
					else if ( !s[2].Read( &nLen ) || static_cast<uint32_t>( nLen ) > 0x40000000 || !s[0].Take( nLen , &q ) )
					{
						return Fail(__LINE__);
					}

					n->blob = q;
					n->blobSize = static_cast<size_t>( nLen );
					return true;
				}
				case 8:
				{
					n->type = 6;
					int32_t nCount;
					if ( !values.s[2].Read( &nCount ) || static_cast<uint32_t>( nCount ) > MaxNodes - nodes )
						return Fail(__LINE__);

					n->kids.reserve( nCount );
					for ( int32_t i = 0; i < nCount; ++i )
					{
						uint8_t tt;
						n->kids.emplace_back();
						if ( !Type( &tt ) || !Node( tt , &n->kids.back() , nDepth + 1 ) )
							return Fail(__LINE__);
					}

					return true;
				}
				case 9:
				{
					n->type = 7;
					int32_t nCount;
					if ( !( version >= 5 ? objectLengths : values.s[2] ).Read( &nCount ) || static_cast<uint32_t>( nCount ) > MaxNodes - nodes )
						return Fail(__LINE__);

					n->kids.reserve( nCount );
					n->names.reserve( nCount );
					for ( int32_t i = 0; i < nCount; ++i )
					{
						uint8_t tt;
						int32_t nId;
						std::string_view Name;
						if ( !Type( &tt ) || !values.s[2].Read( &nId ) || !String( nId , &Name ) )
							return Fail(__LINE__);

						n->names.push_back( Name );
						n->kids.emplace_back();
						if ( !Node( tt , &n->kids.back() , nDepth + 1 ) )
							return Fail(__LINE__);
					}

					return true;
				}
				case 10:
				case 24:
				{
					n->type = 6;
					size_t nCount;
					if ( t == 24 )
					{
						uint8_t b;
						if ( !values.s[0].Read( &b ) )
							return Fail(__LINE__);

						nCount = b;
					}
					else
					{
						int32_t c;
						if ( !values.s[2].Read( &c ) || static_cast<uint32_t>( c ) > MaxNodes - nodes )
							return Fail(__LINE__);

						nCount = static_cast<size_t>( c );
					}

					uint8_t tt;
					if ( !Type( &tt ) )
						return Fail(__LINE__);

					n->kids.reserve( nCount );
					for ( size_t i = 0; i < nCount; ++i )
					{
						n->kids.emplace_back();
						if ( !Node( tt , &n->kids.back() , nDepth + 1 ) )
							return Fail(__LINE__);
					}

					return true;
				}
				case 11:
				{
					int32_t v;
					n->type = 2;
					if ( !s[2].Read( &v ) )
						return Fail(__LINE__);

					n->i = v;
					return true;
				}
				case 12:
				{
					uint32_t v;
					n->type = 2;
					if ( !s[2].Read( &v ) )
						return Fail(__LINE__);

					n->i = v;
					return true;
				}
				case 13:
					n->type = 1;
					n->b = true;
					return true;
				case 14:
					n->type = 1;
					n->b = false;
					return true;
				case 15:
					n->type = 2;
					n->i = 0;
					return true;
				case 16:
					n->type = 2;
					n->i = 1;
					return true;
				case 17:
					n->type = 3;
					n->d = 0.0;
					return true;
				case 18:
					n->type = 3;
					n->d = 1.0;
					return true;
				case 19:
				{
					float f;
					n->type = 3;
					if ( !s[2].Read( &f ) )
						return Fail(__LINE__);

					n->d = f;
					return true;
				}
				case 20:
				{
					int16_t v;
					n->type = 2;
					if ( !s[1].Read( &v ) )
						return Fail(__LINE__);

					n->i = v;
					return true;
				}
				case 21:
				{
					uint16_t v;
					n->type = 2;
					if ( !s[1].Read( &v ) )
						return Fail(__LINE__);

					n->i = v;
					return true;
				}
				case 23:
				{
					uint8_t v;
					n->type = 2;
					if ( !s[0].Read( &v ) )
						return Fail(__LINE__);

					n->i = v;
					return true;
				}
                case 22:
                {
                    int8_t v;
                    n->type = 2;
                    if (!s[0].Read(&v)) return Fail(__LINE__);
                    n->i = v;
                    return true;
                }
                case 26:
                case 27:
                    n->type = 2;
                    n->i = t - 26;
                    return true;
				case 25:
				{
					n->type = 6;
					uint8_t nCount;
					uint8_t tt;
					if ( !values.s[0].Read( &nCount ) || !Type( &tt ) )
						return Fail(__LINE__);

					bool bOk = true;
					n->kids.reserve( nCount );
					for ( uint8_t i = 0; i < nCount && bOk; ++i )
					{
						n->kids.emplace_back();
						bOk = Node( tt , &n->kids.back() , nDepth + 1, &aux );
					}

					return bOk;
				}
				default:
					return Fail(__LINE__);
				}
			}
		};
		auto ReadStrings( Stream_t* pFrom , size_t nCount , std::vector<std::string_view>* pOut ) -> bool
		{
            if (nCount > MaxNodes || nCount > pFrom->n) return Fail(__LINE__);
			pOut->reserve( nCount );
			for ( size_t i = 0; i < nCount; ++i )
			{
				const auto* pEnd = static_cast<const uint8_t*>( std::memchr( pFrom->p , 0 , pFrom->n ) );
				if ( !pEnd )
					return Fail(__LINE__);

				const size_t nLen = static_cast<size_t>( pEnd - pFrom->p );
				pOut->emplace_back( reinterpret_cast<const char*>( pFrom->p ) , nLen );
				pFrom->p += nLen + 1;
				pFrom->n -= nLen + 1;
			}

			return true;
		}
	}

	auto Kv3Node_t::Get( std::string_view Name ) const -> const Kv3Node_t*
	{
		for ( size_t index = 0; index < names.size() && index < kids.size(); ++index )
		{
			if ( names[index] == Name )
				return &kids[index];
		}

		return nullptr;
	}

	auto Kv3Parse( const uint8_t* d , size_t nSize , Kv3Doc_t* pOut ) -> bool
	{
		if ( nSize < 64 )
			return Fail(__LINE__);

		const uint32_t nMagic = Load<uint32_t>( d );
		const int nVersion = nMagic & 0xFF;
		if ( ( nMagic & 0xFFFFFF00 ) != 0x4B563300 || nVersion < 2 || nVersion > 5 )
			return Fail(__LINE__);

		const uint32_t nMethod = Load<uint32_t>( d + 20 );
		const uint16_t nDictionary = Load<uint16_t>( d + 24 );
		const uint16_t nFrame = Load<uint16_t>( d + 26 );
		if ( nMethod > 2 || nDictionary || nFrame != (nMethod == 1 ? 16384 : 0))
			return Fail(__LINE__);

		const uint32_t n1 = Load<uint32_t>( d + 28 );
		const uint32_t n4 = Load<uint32_t>( d + 32 );
		const uint32_t n8 = Load<uint32_t>( d + 36 );
		const uint32_t nTypes = Load<uint32_t>( d + 40 );
		uint32_t nUncompressed = Load<uint32_t>( d + 48 );
		const uint32_t nCompressed = Load<uint32_t>( d + 52 );
		const uint32_t nBlobs = Load<uint32_t>( d + 56 );
		const uint32_t nBlobBytes = Load<uint32_t>( d + 60 );
		for ( const uint32_t v : { n1 , n4 , n8 , nTypes , nUncompressed , nCompressed , nBlobs , nBlobBytes } )
		{
			if ( v > MaxDecodedBytes )
				return Fail(__LINE__);
		}
        if (nBlobs > MaxNodes || (!nBlobs && nBlobBytes) || size_t(nUncompressed) + nBlobBytes > MaxDecodedBytes) return Fail(__LINE__);

		size_t p = 64;
		uint32_t n2 = 0;
        uint32_t frameSizeBytes = 0;
		if ( nVersion >= 4 )
		{
			if ( nSize < p + 8 )
				return Fail(__LINE__);

			n2 = Load<uint32_t>( d + p );
            frameSizeBytes = Load<uint32_t>(d + p + 4);
            if (n2 > MaxDecodedBytes / 2) return Fail(__LINE__);
            if (frameSizeBytes > MaxDecodedBytes || (nMethod != 1 && frameSizeBytes)) return Fail(__LINE__);
			p += 8;
		}

		Kv3Reader_t R{};
		R.version = nVersion;
		if ( nVersion >= 5 )
		{
			if ( nSize < p + 48 )
				return Fail(__LINE__);

			uint32_t H[12];
			std::memcpy( H , d + p , sizeof( H ) );
			p += 48;
			for ( const uint32_t v : H )
			{
				if ( v > MaxDecodedBytes )
					return Fail(__LINE__);
			}

			const uint32_t nUnc1 = H[0] , nComp1 = H[1] , nUnc2 = H[2] , nComp2 = H[3];
			const uint32_t b1 = H[4] , b2 = H[5] , b4 = H[6] , b8 = H[7] , nObjects = H[9];
            if (size_t(nUnc1) + nUnc2 + nBlobBytes > MaxDecodedBytes || nObjects > MaxNodes) return Fail(__LINE__);
            if (size_t(nUnc1) + nUnc2 != nUncompressed) return Fail(__LINE__);
			const size_t nSrc1 = nMethod ? nComp1 : nUnc1;
			if ( p + nSrc1 > nSize || !Decompress( nMethod , d + p , nSrc1 , &pOut->buffer1 , nUnc1 ) )
				return Fail(__LINE__);

			p += nSrc1;
			size_t nPos = 0;
			Streams_t S1;
			if ( !MakeStreams( pOut->buffer1.data() , pOut->buffer1.size() , &nPos , n1 , n2 , n4 , n8 , false , &S1 ) )
				return Fail(__LINE__);
            if (nPos != pOut->buffer1.size()) return Fail(__LINE__);

			int32_t nStrings;
			if ( !S1.s[2].Read( &nStrings ) || static_cast<uint32_t>( nStrings ) > 0x40000000 || !ReadStrings( &S1.s[0] , nStrings , &R.strings ) )
				return Fail(__LINE__);

			R.aux = S1;
			const size_t nSrc2 = nMethod ? nComp2 : nUnc2;
			if ( p + nSrc2 > nSize || !Decompress( nMethod , d + p , nSrc2 , &pOut->buffer2 , nUnc2 ) )
				return Fail(__LINE__);

			p += nSrc2;
			const uint8_t* pBuf2 = pOut->buffer2.data();
			const size_t nBuf2 = pOut->buffer2.size();
			if ( size_t( 4 ) * nObjects > nBuf2 )
				return Fail(__LINE__);

			R.objectLengths = Stream_t{ pBuf2 , size_t( 4 ) * nObjects };
			size_t nPos2 = size_t( 4 ) * nObjects;
			if ( !MakeStreams( pBuf2 , nBuf2 , &nPos2 , b1 , b2 , b4 , b8 , false , &R.values ) )
				return Fail(__LINE__);

			if ( nPos2 + nTypes > nBuf2 )
				return Fail(__LINE__);

			R.types = Stream_t{ pBuf2 + nPos2 , nTypes };
			nPos2 += nTypes;
			if ( nBlobs )
			{
				if ( nPos2 + size_t( 4 ) * nBlobs + 4 > nBuf2 )
					return Fail(__LINE__);

				R.blobLengths = Stream_t{ pBuf2 + nPos2 , size_t( 4 ) * nBlobs };
				nPos2 += size_t( 4 ) * nBlobs;
				if ( Load<uint32_t>( pBuf2 + nPos2 ) != 0xFFEEDD00 )
					return Fail(__LINE__);

				Stream_t Frames{ pBuf2 + nPos2 + 4 , nBuf2 - nPos2 - 4 };
                if (Frames.n != frameSizeBytes) return Fail(__LINE__);
				pOut->blobs.assign( nBlobBytes , 0 );
				if ( nMethod == 0 )
				{
					if ( p + nBlobBytes > nSize )
						return Fail(__LINE__);

					std::memcpy( pOut->blobs.data() , d + p , nBlobBytes );
					p += nBlobBytes;
				}
				else if ( nMethod == 1 )
				{
					size_t nDone = 0;
					while ( Frames.n )
					{
						uint16_t nChunk;
						if ( !Frames.Read( &nChunk ) || p + nChunk > nSize )
							return Fail(__LINE__);

						const size_t nLimit = std::min<size_t>( nDone + nFrame , nBlobBytes );
						if ( !Lz4Block( d + p , nChunk , pOut->blobs.data() , nLimit , nDone , &nDone ) )
							return Fail(__LINE__);

						p += nChunk;
					}

					if ( nDone != nBlobBytes )
						return Fail(__LINE__);
				}
				else
				{
					if ( nCompressed < nComp1 + nComp2 )
						return Fail(__LINE__);

					const size_t nSrc = nCompressed - nComp1 - nComp2;
					if ( p + nSrc > nSize || !ZstdDecompress( pOut->blobs.data() , nBlobBytes , d + p , nSrc ) )
						return Fail(__LINE__);

					p += nSrc;
				}

				R.blobData = Stream_t{ pOut->blobs.data() , pOut->blobs.size() };
				if ( p + 4 > nSize || Load<uint32_t>( d + p ) != 0xFFEEDD00 )
					return Fail(__LINE__);
                p += 4;
			}
			else if ( nPos2 + 4 != nBuf2 || Load<uint32_t>( pBuf2 + nPos2 ) != 0xFFEEDD00 )
			{
				return Fail(__LINE__);
			}
		}
		else
		{
			const bool bZstd = nMethod == 2;
			const size_t nSrc = nMethod ? nCompressed : nUncompressed;
			const size_t nAll = size_t( nUncompressed ) + ( bZstd ? nBlobBytes : 0 );
			if ( p + nSrc > nSize || !Decompress( nMethod , d + p , nSrc , &pOut->buffer1 , nAll ) )
				return Fail(__LINE__);

			p += nSrc;
			const uint8_t* pBuf = pOut->buffer1.data();
			size_t nPos = 0;
			if ( !MakeStreams( pBuf , nUncompressed , &nPos , n1 , n2 , n4 , n8 , true , &R.values ) )
				return Fail(__LINE__);

			int32_t nStrings;
			if ( !R.values.s[2].Read( &nStrings ) || static_cast<uint32_t>( nStrings ) > 0x40000000 )
				return Fail(__LINE__);

			const size_t nStart = nPos;
			Stream_t Rest{ pBuf + nPos , nUncompressed - nPos };
			if ( !ReadStrings( &Rest , nStrings , &R.strings ) )
				return Fail(__LINE__);

			const size_t nUsed = static_cast<size_t>( Rest.p - ( pBuf + nStart ) );
			if ( nUsed > nTypes || Rest.n < nTypes - nUsed )
				return Fail(__LINE__);

			R.types = Stream_t{ Rest.p , nTypes - nUsed };
			size_t nAt = nStart + nTypes;
			if ( nBlobs )
			{
				if ( nAt + size_t( 4 ) * nBlobs + 4 > nUncompressed )
					return Fail(__LINE__);

				R.blobLengths = Stream_t{ pBuf + nAt , size_t( 4 ) * nBlobs };
				nAt += size_t( 4 ) * nBlobs;
				if ( Load<uint32_t>( pBuf + nAt ) != 0xFFEEDD00 )
					return Fail(__LINE__);

				Stream_t Frames{ pBuf + nAt + 4 , nUncompressed - nAt - 4 };
                if (nVersion >= 4 ? Frames.n != frameSizeBytes : (nMethod != 1 && Frames.n)) return Fail(__LINE__);
				if ( bZstd )
				{
					R.blobData = Stream_t{ pBuf + nUncompressed , nBlobBytes };
				}
				else
				{
					pOut->blobs.assign( nBlobBytes , 0 );
					if ( nMethod == 0 )
					{
						if ( p + nBlobBytes > nSize )
							return Fail(__LINE__);

						std::memcpy( pOut->blobs.data() , d + p , nBlobBytes );
						p += nBlobBytes;
					}
					else
					{
						size_t nDone = 0;
						while ( Frames.n )
						{
							uint16_t nChunk;
							if ( !Frames.Read( &nChunk ) || p + nChunk > nSize )
								return Fail(__LINE__);

							const size_t nLimit = std::min<size_t>( nDone + nFrame , nBlobBytes );
							if ( !Lz4Block( d + p , nChunk , pOut->blobs.data() , nLimit , nDone , &nDone ) )
								return Fail(__LINE__);

							p += nChunk;
						}

						if ( nDone != nBlobBytes )
							return Fail(__LINE__);
					}

					R.blobData = Stream_t{ pOut->blobs.data() , pOut->blobs.size() };
				}

				if ( p + 4 > nSize || Load<uint32_t>( d + p ) != 0xFFEEDD00 )
					return Fail(__LINE__);
                p += 4;
			}
			else if ( nAt + 4 != nUncompressed || Load<uint32_t>( pBuf + nAt ) != 0xFFEEDD00 )
			{
				return Fail(__LINE__);
			}
		}
        if (p != nSize) return Fail(__LINE__);

		uint8_t t;
		pOut->root = Kv3Node_t{};
        if (!R.Type(&t) || !R.Node(t, &pOut->root, 0)) return Fail(__LINE__);
        if (R.types.n || R.objectLengths.n || R.blobLengths.n || R.blobData.n) return Fail(__LINE__);
        for (int k = 0; k < 4; ++k)
            if (R.values.s[k].n || (nVersion >= 5 && R.aux.s[k].n)) return Fail(__LINE__);
        return true;
	}

	auto ResourceBlock( const uint8_t* d , size_t nSize , const char* szName , const uint8_t** ppBlock , size_t* pBlockSize ) -> bool
	{
		if ( nSize < 16 )
			return Fail(__LINE__);

		const uint32_t nOffset = Load<uint32_t>( d + 8 );
		const uint32_t nCount = Load<uint32_t>( d + 12 );
        if (Load<uint16_t>(d + 4) != 12 || Load<uint32_t>(d) != nSize || nCount > 1024 ||
            size_t(8) + nOffset > nSize || nCount > (nSize - size_t(8) - nOffset) / 12) return Fail(__LINE__);
		for ( uint32_t i = 0; i < nCount; ++i )
		{
			const size_t o = size_t( 8 ) + nOffset + size_t( 12 ) * i;
			if ( o + 12 > nSize )
				return Fail(__LINE__);

			if ( std::memcmp( d + o , szName , 4 ) )
				continue;

			const size_t nAt = o + 4 + Load<uint32_t>( d + o + 4 );
			const size_t nLen = Load<uint32_t>( d + o + 8 );
			if ( nAt + nLen > nSize )
				return Fail(__LINE__);

			*ppBlock = d + nAt;
			*pBlockSize = nLen;
			return true;
		}

		return false;
	}

    namespace
    {
        void Need(bool ok, const char* reason)
        {
            if (Cancelled()) throw std::runtime_error("Collision loading cancelled");
            if (!ok) throw std::runtime_error(reason);
        }

        const Kv3Node_t& Required(const Kv3Node_t& node, std::string_view name)
        {
            const auto* child = node.Get(name);
            Need(child != nullptr, "Collision shape is missing required data");
            return *child;
        }

        uint32_t UInt(const Kv3Node_t* node, uint32_t fallback = 0)
        {
            if (!node) return fallback;
            Need(node->type == 2 && node->i >= 0 && uint64_t(node->i) <= UINT32_MAX, "Invalid collision integer");
            return static_cast<uint32_t>(node->i);
        }

        float Number(const Kv3Node_t& node)
        {
            Need(node.type == 2 || node.type == 3, "Invalid collision coordinate");
            const double v = node.type == 2 ? double(node.i) : node.d;
            Need(std::isfinite(v) && std::abs(v) <= 1048576.0, "Collision coordinate is outside supported map bounds");
            return static_cast<float>(v);
        }

        void CheckPoint(Vec3 p)
        {
            Need(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
                std::abs(p.x) <= 1048576.f && std::abs(p.y) <= 1048576.f && std::abs(p.z) <= 1048576.f,
                "Collision vertex is outside supported map bounds");
        }

        Vec3 Vector(const Kv3Node_t& node)
        {
            if (node.type == 5)
            {
                Need(node.blobSize == 12, "Invalid collision vector size");
                Vec3 p{Load<float>(node.blob), Load<float>(node.blob + 4), Load<float>(node.blob + 8)};
                CheckPoint(p);
                return p;
            }
            Need(node.type == 6 && node.kids.size() == 3, "Invalid collision vector");
            return {Number(node.kids[0]), Number(node.kids[1]), Number(node.kids[2])};
        }

        std::vector<Vec3> Vertices(const Kv3Node_t& node)
        {
            std::vector<Vec3> result;
            if (node.type == 5)
            {
                Need(node.blobSize % 12 == 0 && node.blobSize / 12 <= MaxVertices, "Invalid collision vertex buffer");
                result.reserve(node.blobSize / 12);
                for (size_t i = 0; i < node.blobSize; i += 12)
                {
                    Vec3 v{Load<float>(node.blob + i), Load<float>(node.blob + i + 4), Load<float>(node.blob + i + 8)};
                    CheckPoint(v);
                    result.push_back(v);
                }
            }
            else
            {
                Need(node.type == 6 && node.kids.size() <= MaxVertices, "Invalid collision vertex array");
                result.reserve(node.kids.size());
                for (const auto& child : node.kids) result.push_back(Vector(child));
            }
            return result;
        }

        std::vector<uint32_t> Integers(const Kv3Node_t* node)
        {
            std::vector<uint32_t> result;
            if (!node) return result;
            if (node->type == 5)
            {
                Need(node->blobSize % 4 == 0 && node->blobSize / 4 <= MaxTriangles, "Invalid collision integer buffer");
                result.resize(node->blobSize / 4);
                if (!result.empty()) std::memcpy(result.data(), node->blob, node->blobSize);
            }
            else
            {
                Need(node->type == 6 && node->kids.size() <= MaxTriangles, "Invalid collision integer array");
                result.reserve(node->kids.size());
                for (const auto& child : node->kids) result.push_back(UInt(&child));
            }
            return result;
        }

        std::vector<std::string> Strings(const Kv3Node_t* node)
        {
            std::vector<std::string> result;
            if (!node) return result;
            Need(node->type == 6, "Invalid collision interaction strings");
            for (const auto& child : node->kids)
            {
                Need(child.type == 4, "Invalid collision interaction string");
                result.emplace_back(child.s);
            }
            return result;
        }

        std::string Lower(std::string value)
        {
            for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            return value;
        }

        bool Contains(const std::vector<std::string>& values, std::string_view value)
        {
            return std::any_of(values.begin(), values.end(), [&](const auto& x) { return Lower(x) == value; });
        }

        CollisionAttribute Attribute(const Kv3Node_t& node)
        {
            Need(node.type == 7, "Invalid collision attribute");
            CollisionAttribute a;
            if (const auto* group = node.Get("m_CollisionGroupString"))
            {
                Need(group->type == 4, "Invalid collision group");
                a.collisionGroup = group->s;
            }
            a.collisionGroupHash = UInt(node.Get("m_CollisionGroup"));
            auto* tags = node.Get("m_InteractAsStrings");
            if (!tags) tags = node.Get("m_PhysicsTagStrings");
            a.interactAs = Strings(tags);
            a.interactExclude = Strings(node.Get("m_InteractExcludeStrings"));
            a.interactWith = Strings(node.Get("m_InteractWithStrings"));
            a.interactAsHashes = Integers(node.Get("m_InteractAs"));
            a.interactExcludeHashes = Integers(node.Get("m_InteractExclude"));
            a.interactWithHashes = Integers(node.Get("m_InteractWith"));
            a.detailLayers = Strings(node.Get("m_DetailLayerStrings"));
            a.detailLayerHashes = Integers(node.Get("m_DetailLayers"));
            a.includeDetailLayerCount = UInt(node.Get("m_nIncludeDetailLayerCount"));
            a.flags = Other;
            const bool excludesPlayer = Contains(a.interactExclude, "player") ||
                std::find(a.interactExcludeHashes.begin(), a.interactExcludeHashes.end(), 2233579705u) != a.interactExcludeHashes.end();
            if (!excludesPlayer)
            {
                if (Contains(a.interactAs, "playerclip")) a.flags = PlayerClip;
                else if (Contains(a.interactAs, "solid") || Contains(a.interactAs, "window") || Contains(a.interactAs, "passbullets") ||
                    (a.interactAs.empty() && a.interactAsHashes.empty() && Lower(a.collisionGroup) == "default")) a.flags = Solid;
            }
            return a;
        }

        Vec3 Sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
        Vec3 Cross(Vec3 a, Vec3 b) { return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x}; }
        double Dot(Vec3 a, Vec3 b) { return double(a.x)*b.x + double(a.y)*b.y + double(a.z)*b.z; }

        class GeometryBuilder
        {
            Geometry& out;
            uint32_t partIndex{};

            uint32_t AppendVertices(const std::vector<Vec3>& positions)
            {
                Need(positions.size() <= MaxVertices - out.vertices.size(), "Collision vertex limit exceeded");
                const auto first = static_cast<uint32_t>(out.vertices.size());
                out.vertices.insert(out.vertices.end(), positions.begin(), positions.end());
                return first;
            }

            void AddTriangle(uint32_t a, uint32_t b, uint32_t c, uint32_t material)
            {
                Need(a < out.vertices.size() && b < out.vertices.size() && c < out.vertices.size(), "Invalid collision triangle index");
                Need(out.triangles.size() < MaxTriangles, "Collision triangle limit exceeded");
                const auto cross = Cross(Sub(out.vertices[b], out.vertices[a]), Sub(out.vertices[c], out.vertices[a]));
                if (Dot(cross, cross) <= 1e-16)
                {
                    ++out.statistics.degenerateTriangles;
                    return;
                }
                const auto& shape = out.shapes.back();
                out.triangles.push_back({a, b, c, static_cast<uint32_t>(out.shapes.size() - 1), shape.attributeIndex, shape.flags, material});
            }

            void Start(const Kv3Node_t& node, ShapeKind kind, uint32_t attr, uint32_t surface, bool approximate)
            {
                Need(attr < out.attributes.size(), "Collision attribute index is out of range");
                const uint32_t flags = out.attributes[attr].flags | (approximate ? Approximation : 0u);
                Shape shape;
                shape.firstTriangle = static_cast<uint32_t>(out.triangles.size());
                shape.attributeIndex = attr;
                shape.flags = flags;
                shape.kind = kind;
                shape.nativeFlags = UInt(node.Get("m_nFlags"));
                shape.debugFlags = UInt(node.Get("m_nDebugFlags"));
                shape.surfacePropertyIndex = surface;
                shape.partIndex = partIndex;
                out.shapes.push_back(shape);
                if (flags & Other) ++out.statistics.ignoredShapes;
            }

            void End()
            {
                auto& shape = out.shapes.back();
                shape.triangleCount = static_cast<uint32_t>(out.triangles.size() - shape.firstTriangle);
            }

            void Hull(const Kv3Node_t& node, uint32_t attr, uint32_t surface)
            {
                Start(node, ShapeKind::Hull, attr, surface, false);
                const auto* positions = node.Get("m_VertexPositions");
                if (!positions) positions = &Required(node, "m_Vertices");
                const auto verts = Vertices(*positions);
                Need(verts.size() >= 3 && verts.size() <= 256, "Invalid convex hull vertex count");
                const uint32_t base = AppendVertices(verts);
                struct Edge { uint8_t next, twin, origin, face; };
                std::vector<Edge> edges;
                const auto& edgeData = Required(node, "m_Edges");
                if (edgeData.type == 5)
                {
                    Need(edgeData.blobSize % 4 == 0 && edgeData.blobSize <= 1024, "Invalid convex hull edge buffer");
                    edges.resize(edgeData.blobSize / 4);
                    if (!edges.empty()) std::memcpy(edges.data(), edgeData.blob, edgeData.blobSize);
                }
                else
                {
                    Need(edgeData.type == 6 && edgeData.kids.size() <= 256, "Invalid convex hull edge array");
                    for (const auto& e : edgeData.kids)
                    {
                        const auto next = UInt(&Required(e, "m_nNext")), twin = UInt(&Required(e, "m_nTwin"));
                        const auto origin = UInt(&Required(e, "m_nOrigin")), face = UInt(&Required(e, "m_nFace"));
                        Need(next <= 255 && twin <= 255 && origin <= 255 && face <= 255, "Invalid convex hull half edge");
                        edges.push_back({uint8_t(next), uint8_t(twin), uint8_t(origin), uint8_t(face)});
                    }
                }
                std::vector<uint32_t> faces;
                const auto& faceData = Required(node, "m_Faces");
                if (faceData.type == 5)
                {
                    Need(faceData.blobSize <= 256, "Invalid convex hull face buffer");
                    for (size_t i = 0; i < faceData.blobSize; ++i) faces.push_back(faceData.blob[i]);
                }
                else
                {
                    Need(faceData.type == 6 && faceData.kids.size() <= 256, "Invalid convex hull face array");
                    for (const auto& f : faceData.kids) faces.push_back(UInt(&Required(f, "m_nEdge")));
                }
                Need(faces.size() >= 1 && edges.size() >= 3, "Empty convex hull topology");
                for (size_t i = 0; i < edges.size(); ++i)
                {
                    const auto& e = edges[i];
                    Need(e.next < edges.size() && e.twin < edges.size() && e.origin < verts.size() && e.face < faces.size(), "Invalid convex hull edge reference");
                    Need(edges[e.twin].twin == i && edges[e.twin].origin == edges[e.next].origin, "Invalid convex hull twin reference");
                }
                std::vector<bool> visited(edges.size());
                for (uint32_t face = 0; face < faces.size(); ++face)
                {
                    uint32_t edge = faces[face];
                    std::vector<uint32_t> polygon;
                    do
                    {
                        Need(edge < edges.size() && !visited[edge] && edges[edge].face == face, "Invalid convex hull face loop");
                        visited[edge] = true;
                        polygon.push_back(edges[edge].origin);
                        edge = edges[edge].next;
                    } while (edge != faces[face]);
                    Need(polygon.size() >= 3, "Convex hull face has fewer than three vertices");
                    for (size_t i = 1; i + 1 < polygon.size(); ++i)
                        AddTriangle(base + polygon[0], base + polygon[i], base + polygon[i + 1], surface);
                }
                Need(std::all_of(visited.begin(), visited.end(), [](bool x) { return x; }), "Convex hull has unreferenced half edges");
                ++out.statistics.hulls;
                End();
            }

            void Mesh(const Kv3Node_t& node, uint32_t attr, uint32_t surface)
            {
                Start(node, ShapeKind::Mesh, attr, surface, false);
                const auto* positions = node.Get("m_VertexPositions");
                if (!positions) positions = &Required(node, "m_Vertices");
                const auto verts = Vertices(*positions);
                const auto base = AppendVertices(verts);
                const auto& tris = Required(node, "m_Triangles");
                const auto materials = Integers(node.Get("m_Materials"));
                const size_t count = tris.type == 5 ? tris.blobSize / 12 : tris.kids.size();
                Need((tris.type == 5 && tris.blobSize % 12 == 0) || tris.type == 6, "Invalid collision triangle buffer");
                Need(count <= MaxTriangles && (materials.empty() || materials.size() == count), "Invalid collision triangle material count");
                for (size_t i = 0; i < count; ++i)
                {
                    uint32_t indices[3];
                    if (tris.type == 5) std::memcpy(indices, tris.blob + i * 12, 12);
                    else
                    {
                        const auto* entry = &tris.kids[i];
                        if (entry->type == 7) entry = &Required(*entry, "m_nIndex");
                        Need(entry->type == 6 && entry->kids.size() == 3, "Invalid collision triangle");
                        for (size_t k = 0; k < 3; ++k) indices[k] = UInt(&entry->kids[k]);
                    }
                    Need(indices[0] < verts.size() && indices[1] < verts.size() && indices[2] < verts.size(), "Collision mesh index is out of range");
                    AddTriangle(base + indices[0], base + indices[1], base + indices[2], materials.empty() ? surface : materials[i]);
                }
                ++out.statistics.meshes;
                End();
            }

            void Curved(const Kv3Node_t& node, uint32_t attr, uint32_t surface, bool capsule)
            {
                Start(node, capsule ? ShapeKind::Capsule : ShapeKind::Sphere, attr, surface, true);
                const auto& centers = Required(node, "m_vCenter");
                Vec3 a, b;
                if (capsule)
                {
                    Need(centers.type == 6 && centers.kids.size() == 2, "Invalid capsule center points");
                    a = Vector(centers.kids[0]); b = Vector(centers.kids[1]);
                }
                else a = b = Vector(centers);
                const float radius = Number(Required(node, "m_flRadius"));
                Need(radius > 0.f && radius <= 65536.f, "Invalid curved collision radius");
                Vec3 axis = Sub(b, a);
                const double length = std::sqrt(Dot(axis, axis));
                axis = length > 1e-8 ? Vec3{float(axis.x / length), float(axis.y / length), float(axis.z / length)} : Vec3{0, 0, 1};
                Vec3 u = Cross(std::abs(axis.z) < .9f ? Vec3{0, 0, 1} : Vec3{1, 0, 0}, axis);
                const double ul = std::sqrt(Dot(u, u));
                u = {float(u.x / ul), float(u.y / ul), float(u.z / ul)};
                const Vec3 v = Cross(axis, u);
                constexpr unsigned sides = 16, hemisphereSteps = 4;
                constexpr double pi = 3.14159265358979323846;
                std::vector<std::array<uint32_t, sides>> rings;
                for (unsigned half = 0; half < 2; ++half)
                {
                    for (unsigned step = 0; step <= hemisphereSteps; ++step)
                    {
                        if (half && step == 0 && length <= 1e-8) continue;
                        const double angle = (half ? 0.0 : -pi / 2) + (pi / 2) * step / hemisphereSteps;
                        const bool pole = (!half && step == 0) || (half && step == hemisphereSteps);
                        const double radial = pole ? 0.0 : radius * std::cos(angle);
                        const double axial = radius * std::sin(angle);
                        const Vec3 center = half ? b : a;
                        std::array<uint32_t, sides> ring{};
                        for (unsigned side = 0; side < sides; ++side)
                        {
                            if (pole && side) { ring[side] = ring[0]; continue; }
                            const double theta = 2 * pi * side / sides;
                            const double du = radial * std::cos(theta), dv = radial * std::sin(theta);
                            Vec3 p{float(center.x + u.x*du + v.x*dv + axis.x*axial),
                                float(center.y + u.y*du + v.y*dv + axis.y*axial), float(center.z + u.z*du + v.z*dv + axis.z*axial)};
                            CheckPoint(p);
                            ring[side] = AppendVertices({p});
                        }
                        rings.push_back(ring);
                    }
                }
                for (size_t ring = 1; ring < rings.size(); ++ring)
                    for (unsigned side = 0; side < sides; ++side)
                    {
                        const auto next = (side + 1) % sides;
                        const auto p = rings[ring - 1][side], q = rings[ring - 1][next];
                        const auto r = rings[ring][next], s = rings[ring][side];
                        if (p != q) AddTriangle(p, q, r, surface);
                        if (r != s) AddTriangle(p, r, s, surface);
                    }
                if (capsule) ++out.statistics.capsules; else ++out.statistics.spheres;
                End();
            }

            void Emit(const Kv3Node_t& node, ShapeKind kind, uint32_t attr, uint32_t surface)
            {
                Need(node.type == 7, "Invalid collision shape object");
                if (kind == ShapeKind::Hull) Hull(node, attr, surface);
                else if (kind == ShapeKind::Mesh) Mesh(node, attr, surface);
                else Curved(node, attr, surface, kind == ShapeKind::Capsule);
            }

        public:
            explicit GeometryBuilder(Geometry& output) : out(output) {}
            void Build(const Kv3Node_t& root)
            {
                const auto& attributes = Required(root, "m_collisionAttributes");
                Need(attributes.type == 6 && !attributes.kids.empty(), "Physics collision attributes are missing");
                for (const auto& a : attributes.kids) out.attributes.push_back(Attribute(a));
                out.surfacePropertyHashes = Integers(root.Get("m_surfacePropertyHashes"));
                const auto& parts = Required(root, "m_parts");
                Need(parts.type == 6, "Physics parts are missing");
                struct Group { const char* list; const char* body; const char* compoundList; ShapeKind kind; };
                constexpr Group groups[] = {
                    {"m_spheres", "m_Sphere", "m_Spheres", ShapeKind::Sphere},
                    {"m_capsules", "m_Capsule", "m_Capsules", ShapeKind::Capsule},
                    {"m_hulls", "m_Hull", "m_Hulls", ShapeKind::Hull},
                    {"m_meshes", "m_Mesh", "m_Meshes", ShapeKind::Mesh}
                };
                for (const auto& part : parts.kids)
                {
                    const auto& shape = Required(part, "m_rnShape");
                    for (const auto& group : groups)
                    {
                        if (const auto* list = shape.Get(group.list))
                        {
                            Need(list->type == 6, "Invalid physics shape list");
                            for (const auto& entry : list->kids)
                            {
                                const auto attr = UInt(&Required(entry, "m_nCollisionAttributeIndex"));
                                const auto surface = UInt(entry.Get("m_nSurfacePropertyIndex"));
                                Emit(Required(entry, group.body), group.kind, attr, surface);
                            }
                        }
                    }
                    if (const auto* compounds = shape.Get("m_compounds"))
                    {
                        Need(compounds->type == 6, "Invalid compound collision list");
                        for (const auto& entry : compounds->kids)
                        {
                            const auto attr = UInt(&Required(entry, "m_nCollisionAttributeIndex"));
                            const auto surface = UInt(entry.Get("m_nSurfacePropertyIndex"));
                            const auto& compound = Required(entry, "m_Compound");
                            for (const auto& group : groups)
                                if (const auto* list = compound.Get(group.compoundList))
                                {
                                    Need(list->type == 6, "Invalid compound child list");
                                    for (const auto& child : list->kids) Emit(child, group.kind, attr, surface);
                                }
                        }
                    }
                    ++partIndex;
                }
                Need(!out.triangles.empty(), "Resource contains no collision surfaces");
                out.boundsMin = out.boundsMax = out.vertices.front();
                for (const Vec3 p : out.vertices)
                {
                    out.boundsMin = {std::min(out.boundsMin.x, p.x), std::min(out.boundsMin.y, p.y), std::min(out.boundsMin.z, p.z)};
                    out.boundsMax = {std::max(out.boundsMax.x, p.x), std::max(out.boundsMax.y, p.y), std::max(out.boundsMax.z, p.z)};
                }
            }
        };
    }

    bool DecodeResourceGeometry(const uint8_t* data, size_t size, Geometry& output,
        std::string& error, const std::atomic_bool* cancel)
    {
        output = {};
        error.clear();
        cancellation = cancel;
        failureLine = 0;
        struct ClearCancellation { ~ClearCancellation() { cancellation = nullptr; } } clear;
        try
        {
            Need(data && size >= 16 && size <= MaxDecodedBytes, "Invalid compiled collision resource size");
            const uint8_t* block = nullptr;
            size_t blockSize = 0;
            Need(ResourceBlock(data, size, "PHYS", &block, &blockSize) || ResourceBlock(data, size, "DATA", &block, &blockSize), "Resource has no physics collision block");
            Kv3Doc_t document;
            if (!Kv3Parse(block, blockSize, &document))
            {
                error = Cancelled() ? "Collision loading cancelled" : "Unsupported or malformed binary collision data (stage " + std::to_string(failureLine) + ")";
                return false;
            }
            Geometry decoded;
            decoded.statistics.kv3Version = Load<uint32_t>(block) & 0xff;
            decoded.statistics.compressionMethod = Load<uint32_t>(block + 20);
            GeometryBuilder(decoded).Build(document.root);
            Need(!Cancelled(), "Collision loading cancelled");
            output = std::move(decoded);
            return true;
        }
        catch (const std::bad_alloc&)
        {
            error = "Insufficient memory to decode map collision";
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
        return false;
    }

    bool FindPhysicsDependencies(const uint8_t* data, size_t size,
        std::vector<std::string>& paths, std::string& error, const std::atomic_bool* cancel)
    {
        paths.clear();
        error.clear();
        cancellation = cancel;
        failureLine = 0;
        struct ClearCancellation { ~ClearCancellation() { cancellation = nullptr; } } clear;
        try
        {
            Need(data && size >= 16 && size <= MaxDecodedBytes, "Invalid compiled model resource size");
            const uint8_t* block = nullptr;
            size_t blockSize = 0;
            Need(ResourceBlock(data, size, "DATA", &block, &blockSize), "Model has no resource data block");
            Kv3Doc_t document;
            Need(Kv3Parse(block, blockSize, &document), "Unsupported or malformed compiled model data");
            auto references = Strings(document.root.Get("m_refPhysicsData"));
            Need(references.size() <= 32, "Model has too many external physics resources");
            for (auto& path : references)
            {
                std::replace(path.begin(), path.end(), '\\', '/');
                Need(!path.empty() && path.size() <= 512 && path.front() != '/' && path.find(':') == std::string::npos &&
                    path.find('\0') == std::string::npos && path.find("..") == std::string::npos,
                    "Invalid external physics resource path");
                const auto lower = Lower(path);
                const bool compiled = lower.ends_with(".vphys_c");
                Need(compiled || lower.ends_with(".vphys"), "Unsupported external physics resource type");
                if (!compiled) path += "_c";
                paths.push_back(std::move(path));
            }
            return true;
        }
        catch (const std::bad_alloc&) { error = "Insufficient memory to inspect model collision"; }
        catch (const std::exception& e) { error = e.what(); }
        paths.clear();
        return false;
    }
}
