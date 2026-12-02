//=============================================================================
// Blobulator (paint-blob isosurface renderer) is not built for this port:
// the gel still exists in gameplay, it just isn't drawn as metaballs.
//=============================================================================
#include "mathlib/mathlib.h"
#include "blobulator/iblob_renderer.h"

namespace Blobulator
{
	const float g_ExclusionXMin = -16384.0f, g_ExclusionXMax = 16384.0f;
	const float g_ExclusionYMin = -16384.0f, g_ExclusionYMax = 16384.0f;
	const float g_ExclusionZMin = -16384.0f, g_ExclusionZMax = 16384.0f;

	void RenderBlob( bool, IMatRenderContext *, IMaterial *, const BlobRenderInfo_t &, const matrix3x4_t *, int, ImpParticle *, int ) {}
	void FrameUpdate( int ) {}
	void ShutdownBlob() {}
}
