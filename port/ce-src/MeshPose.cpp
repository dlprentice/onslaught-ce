// MeshPose.cpp: reconstructed from MeshPose.obj (004b4ab0..004b512f), with EvaluatePose restored from
// Stuart's October 14 source drop. It builds a render thing's cached pose (meshpose.h): each part's transform.
#include "common.h"
#include "mesh.h"
#include "meshpose.h"
#include "renderablething.h"
#include "Motioncontroller.h"
#include "game.h"
#include "RenderThing.h"
#include "mathsconst.h"

// FUNCTION: 0x004b4ab0 init:ZERO_FVECTOR
// FUNCTION: 0x004b4ad0 init:ID_FMATRIX

//******************************************************************************************
// A part and its children, each given the transform of its parent.
void CMeshPose::Build(FVector pos, FMatrix ori, CMeshPart *part, IRenderableThing *thing, CRenderThing *rt, SINT frame)	// FUNCTION: 0x004b4ba0
{
	CMeshPart	*parent;
	SINT		f = frame;
	CMeshPart::EvaluateAnimatedTransform(thing, &pos, &ori, part, &parent, &f);
	mOrientations[part->mPartNumber] = ori;
	mPositions[part->mPartNumber] = pos;
	mParents[part->mPartNumber] = parent->mPartNumber;
	mFrames[part->mPartNumber] = f;
	for (SINT i = 0; i < part->mNumChildren; i++)
		Build(pos, ori, part->mChildren[i], thing, rt, f);
}

//******************************************************************************************
// Rebuilds the pose once per render frame at most, and otherwise only every 30 frames unless forced.
BOOL CMeshPose::Update(CMesh *mesh, IRenderableThing *thing, CRenderThing *rt, BOOL force)	// FUNCTION: 0x004b4cd0
{
	SINT	frame = GAME.GetRenderFrameNumber();
	if (frame == mLastFrame)
		return FALSE;
	if ((frame < mLastFrame + 30) && (!force))
		return FALSE;

	CMotionController	*mc = thing->GetMotionController();
	float	time = 0;
	SINT	anim = thing->GetRealAnimIndex();
	mLastFrame = -9999;
	if ((mesh->mNumAnimModes) && (anim >= 0))
	{
		CAnimMode	*ma = &mesh->mAnimModes[anim];
		if (ma)
		{
			float	t = thing->GetRenderFrame();
			time = ma->mFrameScaler * t + ma->mStart;
		}
	}
	if (mc)
		mc->Unknown8();

	Build(ZERO_FVECTOR, ID_FMATRIX, mesh->mParts[0], thing, rt, 0);
	mLastFrame = frame;
	mLastTime = time;
	return TRUE;
}

//******************************************************************************************
// Adapted from Stuart's MeshPose.cpp:89-137, CMeshPose::GetPoseTransforms, at c3d8ac46.
// Keep the existing ABI/names: his output references are our pointer parameters, GetPose() is mPose,
// and his default GetWorldTransforms argument is written explicitly. The source's separate guards,
// direct frame read, product-first position sum and else-scoped fallback reproduce all retail bytes
// and references without the former pose self-copy branch or named-position-reference stand-ins.
#ifndef BEA_SEALED /* ce: 0027 */
// Port (patch 0027): retain the previously validated Clang control flow and operand order.
// The byte-matching VC6 source uses Stuart's newly supplied form; that alone does not prove
// Clang floating-point parity. The two historical no-code stand-ins remain in this port mirror.
void CMeshPart::EvaluatePose(CRenderThing *rt, IRenderableThing *thing, CMeshPart *part, FVector *pos, FMatrix *ori, BOOL local, BOOL force)	// FUNCTION: 0x004b4de0
#else
void CMeshPart::EvaluatePose(CRenderThing *rt, IRenderableThing *thing, CMeshPart *part, FVector *pos, FMatrix *ori, BOOL local, BOOL force) // FUNCTION: 0x004b4de0
#endif /* ce */
{
#ifndef BEA_SEALED /* ce: 0027 */
	*pos = ZERO_FVECTOR;
	*ori = ID_FMATRIX;
	CMeshPose	*pose = rt->mPose;
	CMesh		*mesh = rt->GetRTMesh();
	if ((!mesh) || (!part))
		return;

	if ((pose) && (GAME.GetRenderFrameNumber() > 1))
	{
		pose->Update(mesh, thing, rt, force);
		*pos = pose->mPositions[part->mPartNumber];
		if (!pose)
			pose = rt->mPose;	// STAND-IN (frame-layout): the same pointer again (see above)
		*ori = pose->mOrientations[part->mPartNumber];
		if (!local)
		{
			FVector	tpos = thing->GetRenderPos();
			FMatrix	tori = thing->GetRenderOrientation();
			FVector	&p = *pos;	// STAND-IN (operand-order): see above
			// Port (patch 0027): the position's rows have their own VC6 sum orders too (004b4ef2..004b4f3f):
			// X sums (Y + X) + Z, Y and Z sum (X + Y) + Z; maths.h's operator (patch 0010) sums (Z + Y) + X.
			FVector	rotated(((tori.Row[0].Y * p.Y) + (tori.Row[0].X * p.X)) + (tori.Row[0].Z * p.Z),
							((tori.Row[1].X * p.X) + (tori.Row[1].Y * p.Y)) + (tori.Row[1].Z * p.Z),
							((tori.Row[2].X * p.X) + (tori.Row[2].Y * p.Y)) + (tori.Row[2].Z * p.Z));
			*pos = tpos + rotated;
			// Port (patch 0027): this cached-pose world transform has its own VC6 sum order
			// (004b4f7b..004b50b9), distinct from the other cached transform and maths.h.
			// Preserve the complete input until all nine outputs have been evaluated.
			FMatrix localPose = *ori;
			FMatrix world;
			world.Row[0].X = ((tori.Row[0].X * localPose.Row[0].X) + (tori.Row[0].Y * localPose.Row[1].X)) + (tori.Row[0].Z * localPose.Row[2].X);
			world.Row[0].Y = ((tori.Row[0].Y * localPose.Row[1].Y) + (tori.Row[0].X * localPose.Row[0].Y)) + (tori.Row[0].Z * localPose.Row[2].Y);
			world.Row[0].Z = ((tori.Row[0].Z * localPose.Row[2].Z) + (tori.Row[0].Y * localPose.Row[1].Z)) + (tori.Row[0].X * localPose.Row[0].Z);
			world.Row[1].X = ((tori.Row[1].X * localPose.Row[0].X) + (tori.Row[1].Y * localPose.Row[1].X)) + (tori.Row[1].Z * localPose.Row[2].X);
			world.Row[1].Y = ((tori.Row[1].X * localPose.Row[0].Y) + (tori.Row[1].Y * localPose.Row[1].Y)) + (tori.Row[1].Z * localPose.Row[2].Y);
			world.Row[1].Z = ((tori.Row[1].Z * localPose.Row[2].Z) + (tori.Row[1].X * localPose.Row[0].Z)) + (tori.Row[1].Y * localPose.Row[1].Z);
			world.Row[2].X = ((tori.Row[2].X * localPose.Row[0].X) + (tori.Row[2].Y * localPose.Row[1].X)) + (tori.Row[2].Z * localPose.Row[2].X);
			world.Row[2].Y = ((tori.Row[2].X * localPose.Row[0].Y) + (tori.Row[2].Y * localPose.Row[1].Y)) + (tori.Row[2].Z * localPose.Row[2].Y);
			world.Row[2].Z = ((tori.Row[2].Z * localPose.Row[2].Z) + (tori.Row[2].X * localPose.Row[0].Z)) + (tori.Row[2].Y * localPose.Row[1].Z);
			*ori = world;
		}
		return;
	}

	SINT	frame;
	float	fraction;
	if (thing->GetRealAnimIndex() >= 0)
		frame = part->ResolveFrameNumber(thing->GetRenderFrame(), thing->GetRealAnimIndex(), &fraction, thing->GetMotionController());
	else
		frame = 0;
	part->GetWorldTransforms(frame, frame, 0, thing, ori, pos, local != 0, TRUE, 0);
#else
    *pos = ZERO_FVECTOR;
    *ori = ID_FMATRIX;
    CMeshPose *pose = rt->mPose;
    CMesh *mesh = rt->GetRTMesh();
    if (!mesh)
        return;
    if (!part)
        return;
    if ((pose) && (GAME.mRenderFrameNumber > 1))
    {
        pose->Update(mesh, thing, rt, force);
        *pos = pose->mPositions[part->mPartNumber];
        *ori = pose->mOrientations[part->mPartNumber];
        if (!local)
        {
            FVector tpos = thing->GetRenderPos();
            FMatrix tori = thing->GetRenderOrientation();
            *pos = (tori * *pos) + tpos;
            *ori = tori * *ori;
        }
    }
    else
    {
        if (part)
        {
            SINT frame;
            float fraction;
            if (thing->GetRealAnimIndex() >= 0)
                frame = part->ResolveFrameNumber(thing->GetRenderFrame(), thing->GetRealAnimIndex(), &fraction, thing->GetMotionController());
            else
                frame = 0;
            part->GetWorldTransforms(frame, frame, 0.0f, thing, ori, pos, local ? true : false, true, 0);
        }
    }
#endif /* ce */
}
