// DXCockpit.cpp: the PC cockpit's drawing (CDXCockpit::Render, 0053bb50). Not in Stuart's release; reconstructed
// from the retail code. The object's maths constants open it (0053ba60, 0053ba80).

#include "common.h"
#include "mathsconst.h"	// FUNCTION: 0x0053ba60 init:ZERO_FVECTOR
						// FUNCTION: 0x0053ba80 init:ID_FMATRIX
#include "Cockpit.h"
#include "BattleEngine.h"
#include "RenderThing.h"
#include "meshrenderer.h"
#include "ltshell.h"
#include "engine.h"
#ifndef BEA_SEALED /* ce: 0376 */
#ifdef CE_VERSION
extern "C" void PortCeMuspellCockpitBegin(CBattleEngine *be, CRenderThing *rt) __attribute__((weak));
extern "C" void PortCeMuspellCockpitEnd(void) __attribute__((weak));
#endif
#endif /* ce */

//******************************************************************************************
void	CDXCockpit::Render()	// FUNCTION: 0x0053bb50
{
	if (mShouldRender)
	{
		// the cockpit never draws its debug bounds
		BOOL	debug = FALSE;
		if (ENGINE.mDrawDebugStuff & 4)
		{
			ENGINE.ToggleDebugDraw(4);
			debug = TRUE;
		}

		LT.SRS(D3DRS_NORMALIZENORMALS, TRUE);
		if (mRenderThing)
		{
			// a stealthy battle engine's cockpit fades with it
			DWORD	flags = 0;
			if (mBattleEngine->GetStealth() > 5.f)
			{
#ifndef BEA_SEALED /* ce: 0033 */
				MESH_ALPHA = SINT(255.f-(mBattleEngine->GetStealth()*2.55f /* retail 005d8c74: mBattleEngine->GetStealth()/100.0f*255.0f */));	// Stuart's spelling (BattleEngine.cpp): one shared COMDAT constant in retail
#else
				MESH_ALPHA = SINT(255.f-(mBattleEngine->GetStealth()/100.0f*255.0f));	// Stuart's spelling (BattleEngine.cpp): one shared COMDAT constant in retail
#endif /* ce */
				flags = 0x40;
			}
#ifndef BEA_SEALED /* ce: 0376 */
#ifdef CE_VERSION
			if (PortCeMuspellCockpitBegin) PortCeMuspellCockpitBegin(mBattleEngine, mRenderThing);
#endif
#endif /* ce */
			mRenderThing->Render(flags);
#ifndef BEA_SEALED /* ce: 0376 */
#ifdef CE_VERSION
			if (PortCeMuspellCockpitEnd) PortCeMuspellCockpitEnd();
#endif
#endif /* ce */
			MESH_ALPHA = 255;
		}
		LT.SRS(D3DRS_NORMALIZENORMALS, FALSE);

		if (debug)
			ENGINE.ToggleDebugDraw(4);
	}
}
