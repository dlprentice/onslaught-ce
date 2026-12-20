// MCDestructableSegments.cpp: CDestructableSegmentsMotionController, the motion controller of a unit built of
// destroyable segments (reconstructed; Stuart's file is not in his release). A falling core drops and tilts; broken
// parts are hidden from collision, and each part draws its damage stage.

#include	"common.h"

#define MCDESTRUCTABLESEGMENTS_CPP
#include	"Motioncontroller.h"
#include	"DestructableSegmentsController.h"
#include	"mesh.h"
#include	"unit.h"

#include	<string.h>

// The per-file maths constants from maths.h:
// FUNCTION: 0x00494b70 init:ZERO_FVECTOR
// FUNCTION: 0x00494b90 init:ID_FMATRIX

//*********************************************************************************
CDestructableSegmentsMotionController::CDestructableSegmentsMotionController(CDestructableSegmentsController *segments)	// FUNCTION: 0x00494c60
{
	mSegments = segments;
	mThing = segments->mOwner;
}

// FUNCTION: 0x00494ca0 ??_GCDestructableSegmentsMotionController@@UAEPAXI@Z

//*********************************************************************************
CDestructableSegmentsMotionController::~CDestructableSegmentsMotionController()	// FUNCTION: 0x00494cc0
{
	mThing = NULL;
	mSegments = NULL;
}

//*********************************************************************************
// a falling core drops, and leans the further it has fallen
void	CDestructableSegmentsMotionController::GetPartTransform(CMeshPart *part, FVector *pos, FMatrix *ori, bool world)	// FUNCTION: 0x00494ce0
{
	float	fall = mSegments->GetCoreFall(part->mPartNumber);
	pos->Z += fall;

	if (fall > 0.0)
	{
		float	lean = fall;
		if (lean > 2.f)
			lean = 2.f;
#ifndef BEA_SEALED /* ce: 0345 */
		// Port (patch 0251): retail expands FMatrix(0, pitch, roll) and *ori * tilt inline here (00494d29..00494f57):
		// the cosines and sin(roll) and sin(pitch) are stored as floats, and sin(pitch) * sin(roll) takes the unrounded
		// sine but sin(pitch) * cos(roll) the stored one (MakeRotationF, retail's 004062d0, takes it unrounded for both).
		// Each cell of the product sums (Z + Y) + X in column X, (Z + X) + Y in column Y and (X + Z) + Y in column Z.
		float	pitch = lean * 0.04f /* retail 005d8ca8: / 25.0f */;
		volatile float	roll = lean * 0.071428575f /* retail 005dc2a4: / 14.f */;
		volatile float	cy = cosf(0.0f), sy = sinf(0.0f);
		volatile float	cr = cosf(roll), sr = sinf(roll);
		volatile float	cp = cosf(pitch);
		long double	spu = bea_x87_fsinl(pitch);
		volatile float	sp = (float)spu;
		volatile float	spsr = (float)(spu * sr);
		volatile float	spcr = sp * cr;
		float	t00 = cr * cy - spsr * sy, t01 = -(cp * sy), t02 = spcr * sy + sr * cy;
		float	t10 = spsr * cy + cr * sy, t11 = cp * cy, t12 = sr * sy - spcr * cy;
		float	t20 = -(cp * sr), t21 = sp, t22 = cp * cr;
		FMatrix	&a = *ori;
		FVector	r0(((a.Row[0].Z * t20) + (a.Row[0].Y * t10)) + (a.Row[0].X * t00), ((a.Row[0].Z * t21) + (a.Row[0].X * t01)) + (a.Row[0].Y * t11),
			((a.Row[0].X * t02) + (a.Row[0].Z * t22)) + (a.Row[0].Y * t12));
		FVector	r1(((a.Row[1].Z * t20) + (a.Row[1].Y * t10)) + (a.Row[1].X * t00), ((a.Row[1].Z * t21) + (a.Row[1].X * t01)) + (a.Row[1].Y * t11),
			((a.Row[1].X * t02) + (a.Row[1].Z * t22)) + (a.Row[1].Y * t12));
		FVector	r2(((a.Row[2].Z * t20) + (a.Row[2].Y * t10)) + (a.Row[2].X * t00), ((a.Row[2].Z * t21) + (a.Row[2].X * t01)) + (a.Row[2].Y * t11),
			((a.Row[2].X * t02) + (a.Row[2].Z * t22)) + (a.Row[2].Y * t12));
		*ori = FMatrix(r0, r1, r2);
#else
		FMatrix	tilt(0, lean / 25.0f, lean / 14.f);
		*ori = *ori * tilt;
#endif /* ce */
	}

	mSegments->mChanged = FALSE;
}

//*********************************************************************************
void	CDestructableSegmentsMotionController::Unknown6(CMeshPart *part, SINT *flags)	// FUNCTION: 0x00494fa0
{
	if (part->mIsChained)
	{
		*flags |= 1;
		return;
	}
	if (!mSegments->CanUse(part->mPartNumber))
		*flags |= 1;
	else
		*flags &= ~1;
}

//*********************************************************************************
SINT	CDestructableSegmentsMotionController::Unknown7(CMeshPart *part)	// FUNCTION: 0x00494ff0
{
	if (part->mIsChained)
		return 0;
	return mSegments->GetDamageStage(part->mPartNumber);
}

//*********************************************************************************
BOOL	CDestructableSegmentsMotionController::Unknown9()	// FUNCTION: 0x004fdc10
{
	return TRUE;
}

//******************************************************************************************
BOOL	CDestructableSegmentsMotionController::Unknown8()	// FUNCTION: 0x00495020
{
	return mSegments->mChanged;
}

//*********************************************************************************
BOOL	CDestructableSegmentsMotionController::CanOptimisePart(CMeshPart *part)	// FUNCTION: 0x00495030
{
	if (!strnicmp(part->mName, "CORE", 4))
		return FALSE;
	if (part->mNumChainedParts > 0)
		return FALSE;
	if (!strnicmp(part->mName, "x1", 2))
		return FALSE;
	if ((part->mPartType == 1) && (part->mNumTriangles > 20))
		return FALSE;
	return TRUE;
}

//*********************************************************************************
BOOL	CDestructableSegmentsMotionController::CanMergePart(CMeshPart *part)	// FUNCTION: 0x00495090
{
	if (!strnicmp(part->mName, "CORE", 4))
		return FALSE;
	if (!strnicmp(part->mName, "x1", 2))
		return FALSE;
	if (part->mNumChainedParts > 0)
		return FALSE;
	if ((part->mPartType == 1) && (part->mNumTriangles > 20))
		return FALSE;
	return TRUE;
}

//*********************************************************************************
BOOL	CDestructableSegmentsMotionController::HasCore(CMesh *mesh)	// FUNCTION: 0x004950f0
{
	for (SINT i = 0; i < mesh->mNumParts; i++)
		if (!strnicmp(mesh->GetPart(i)->mName, "CORE", 4))
			return TRUE;
	return FALSE;
}
