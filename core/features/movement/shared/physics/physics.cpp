#include "physics.h"

#include <cmath>

namespace movement::shared::physics
{
	// minss: the second operand when unordered
	static auto MinSS( float A , float B ) -> float { return A < B ? A : B; }

	// What the decompiler shows as fminf is minss here
	static auto FMin( float A , float B ) -> float { return MinSS( A , B ); }

	auto Quantize( const Coder_t* pCoder , float flValue ) -> float
	{
		if ( !pCoder->valid )
			return flValue;

		const float flLow = pCoder->low;
		float flClamped;
		if ( flLow <= flValue )
			flClamped = FMin( pCoder->high , flValue );
		else
			flClamped = flLow;

		if ( pCoder->flags & 1 )
			return flClamped;

		if ( !( flLow <= flClamped ) )
			return pCoder->low;

		const float flHigh = pCoder->high;
		if ( flClamped > flHigh )
			return flHigh;

		// Exact values the encoder keeps ( low , high , zero )
		const uint32_t nSpecial = pCoder->bits >> 4;
		const float Special[3] = { flLow , flHigh , 0.0f };
		for ( int i = 0; i < 3; ++i )
		{
			if ( ( nSpecial >> i ) & 1 )
			{
				if ( flClamped == Special[i] )
					return Special[i];
			}
		}

		const double flScaled = static_cast<double>( flClamped - flLow ) * pCoder->scale + 0.5;
		// cvttsd2si to 64 bits , the low 32 of it unsigned ( 0 when out of range )
		int64_t nSteps = 0;
		if ( std::isfinite( flScaled ) && !( flScaled >= 9.223372036854776e18 ) && -9.223372036854776e18 <= flScaled )
			nSteps = static_cast<int64_t>( flScaled );

		const float flResult = static_cast<float>( static_cast<double>( flHigh - flLow ) * ( static_cast<double>( static_cast<uint32_t>( nSteps ) ) * pCoder->inv ) +
		                                           static_cast<double>( flLow ) );
		if ( flHigh > flResult )
			return flResult;

		return flHigh;
	}
}
