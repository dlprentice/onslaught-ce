// SPDX-License-Identifier: GPL-3.0-only
// port/game/ce_modspage.cpp: the Onslaught CE page's Mods page (public builds only): every mod in the player's mods folder as a row of
// the game's own options-style list, "Name: On", "Name: Off" or "Name: Can't Load", with what the highlighted mod is under the list (what
// it says of itself, who made it, what it shares with another mod that is on, or why it cannot load and what to do). Choosing a row
// drops down the game's own list of choices, here the things that can be done with the mod: Turn On or Turn Off, Move Up, Move Down
// (the order of the list is the order the mods load in: a lower mod wins a file two of them change) and Details. A change is written
// to ce.ini's mods= line at once and applies at the next start, which the page says while that is so. Nothing else is written, no mod
// file is changed, and the running game keeps the mods it loaded.
//
// What the page knows and every sentence it shows are in ce_modspage_model.h (run on the host by port/tools/ce_modspage_tests.py); this
// file is the drawing and the input, on the game's menu classes, inside the CE page's frame (ce_frontend.cpp) as its other lists are.
//
// Offered only with mods_menu=1 in ce.ini (an unfinished feature, off by default, read once) and only in a build whose mod loader is on,
// and never while the CE menus are off (replays, recordings, the test harness): those runs see exactly the CE page they saw before.
#ifdef CE_VERSION

#include "common.h"
#include "frontend.h"
#include "PauseMenu.h"
#include "MenuItem.h"
#include "MenuOptionsList.h"
#include "FEMessBox.h"
#include "ltshell.h"
#include "renderinfo.h"
#include "text.h"
#include "TransitionHelpers.h"
#include "data/MissionScripts/text/text.stf"
#include "ce_menu_fit.h"
#include "ce_name_text.h"
#include "ce_modspage.h"
#include "../platform/common/portlog.h"
#include <stdio.h>
#include "ce_modspage_model.h"
#include "../platform/common/ce_ps2_import.h"

#include <stdio.h>
#include <string.h>

#define MEMTYPE_MENUITEM	((EMemoryType)0x80)
#define FEP_CE				FEP_LANGUAGE_TEST		// the CE page's slot (ce_frontend.cpp)

bool			PortCeMenus();								// ce_frontend.cpp
float			PortCeValueGap();							// ce_menu_fit.cpp
const char		*PortGameDir();								// linux/paths.cpp, windows/files.cpp
const char		*PortUserDir();
extern "C" int	CE_SettingGetBool(const char *key, int def);	// ce.cpp
extern "C" int	CE_OpenModsFolder(void);					// ce.cpp
bool			PortCeBonusModLevelAvailable(int level);	// ce_bonus.cpp: an active mod supplies the level
bool			PortCeBonusStartModLevel(int level);

namespace {

// Text colours are authored for a doubling colour stage (ce_frontend.cpp, CCeBack::kGrey): the colour given is half of what is seen.
const DWORD	kCream = 0xff7f6f5f;			// what describes (the colour of the original's Multiplayer description): about 253, 221, 189 on the screen
const DWORD	kGrey = 0xff6c6c6c;				// a note or by-line: about 216 grey on the screen (matches Museum's light grey contrast on dark navy)
const DWORD	kRed = 0xff7f3838;				// a failed state's word: about 255, 112, 112 on the screen (crisp coral-red on dark navy)

// The list's rows: ten mods on one page, or nine and More Mods when there are more; then Open Mods Folder, Import PS2 Level 888... and Back.
// Up to twelve items keep 20-pixel rows; thirteen use 18-pixel rows so the first row stays below the title bar and hints/note fit above the help bar.
const int	kSlots = kCeModsSlots;
const float	kHintWidth = 420.f;
const float	kNoteFoot = 449.f;				// the note ends here: the help bar starts at y 455
int			sRowHeight = 20;

CeModsModel	sModel;

int		Shown(int c)
{
	return PLATFORM.Font(FONT_SMALL)->CanDisplay((WCHAR)c) ? 1 : 0;
}

// Latin-1 text in the game's 2-byte characters (the model has already kept to the face's characters).
void	Widen(WCHAR *out, int n, const char *in)
{
	int i = 0;
	for (; in[i] && i < n - 1; i++)
		out[i] = (WCHAR)(unsigned char)in[i];
	out[i] = 0;
}

int		Width(const WCHAR *text)
{
	SIZE size;
	PLATFORM.Font(FONT_SMALL)->GetTextExtent((WCHAR *)text, &size);
	return size.cx;
}

// Bounds-checked word wrap matching SWordWrapFill (40 lines of 99 chars + NUL). Replaces engine
// CDXBitmapFont::WordWrap() (src/Font.cpp), which has no bounds check on col < 99 or its stack tmp[200]
// and overflows on narrow-glyph runs such as "iiii..." or "....".
static const int	kWrapMaxLines = 40;
static const int	kWrapMaxChars = 99;

template <typename Char, typename WidthFn>
int		CeModWordWrap(Char (*lines)[100], int maxLines, const Char *text, float maxWidth, WidthFn width)
{
	if (maxLines > kWrapMaxLines)
		maxLines = kWrapMaxLines;
	for (int l = 0; l < maxLines; l++)
		lines[l][0] = 0;
	if (!text || !*text || maxLines <= 0)
		return 0;

	Char	cur[100], trial[100];
	cur[0] = 0;
	int		lineCount = 0;
	int		len = 0;
	const Char *p = text;

	auto flushLine = [&]() {
		for (int i = 0; i <= len; i++)
			lines[lineCount][i] = cur[i];
		lineCount++;
		cur[0] = 0;
		len = 0;
	};

	while (*p && lineCount < maxLines)
	{
		if (*p == Char(' '))
		{
			p++;
			continue;
		}
		int w = 0;
		while (p[w] && p[w] != Char(' '))
			w++;

		const int sep = len > 0 ? 1 : 0;
		if (len + sep + w <= kWrapMaxChars)
		{
			for (int i = 0; i < len; i++)
				trial[i] = cur[i];
			if (sep)
				trial[len] = Char(' ');
			for (int i = 0; i < w; i++)
				trial[len + sep + i] = p[i];
			trial[len + sep + w] = 0;
			if (float(width(trial)) < maxWidth)
			{
				for (int i = 0; i <= len + sep + w; i++)
					cur[i] = trial[i];
				len += sep + w;
				p += w;
				continue;
			}
		}

		if (len > 0)
		{
			flushLine();
			continue;
		}

		int fit = 0;
		const int limit = w < kWrapMaxChars ? w : kWrapMaxChars;
		for (int n = 1; n <= limit; n++)
		{
			for (int i = 0; i < n; i++)
				trial[i] = p[i];
			trial[n] = 0;
			if (float(width(trial)) >= maxWidth)
				break;
			fit = n;
		}
		const int take = fit > 0 ? fit : 1;
		for (int i = 0; i < take; i++)
			lines[lineCount][i] = p[i];
		lines[lineCount][take] = 0;
		lineCount++;
		p += take;
	}
	if (len > 0 && lineCount < maxLines)
		flushLine();
	return lineCount;
}

// text wrapped to the hint's width, each line centred on the page, from y down, at most `most` lines: a text that needs more ends its
// last line with "..." (the whole of it is in the mod's Details). Returns the number of lines drawn. Only the first kHintChars characters
// are wrapped (the lines under the list hold fewer).
const int	kHintChars = 300;

int		Lines(const char *text, float y, DWORD colour, int most)
{
	if (!text || !*text || most <= 0)
		return 0;
	static SWordWrapFill fill;
	static WCHAR buf[kHintChars + 1];
	Widen(buf, kHintChars + 1, text);
	CDXBitmapFont *font = PLATFORM.Font(FONT_SMALL);
	int n = CeModWordWrap(fill.c, kWrapMaxLines, buf, kHintWidth, Width);
	if (n == 2 && most >= 2)
	{
		auto measure = [](const WCHAR *first, int count) -> float {
			WCHAR piece[100];
			if (count > kWrapMaxChars)
				count = kWrapMaxChars;
			memcpy(piece, first, size_t(count) * sizeof(WCHAR));
			piece[count] = 0;
			return float(Width(piece));
		};
		float widest = 0.f;
		const int at = CeBreakAt(buf, measure, &widest);
		if ((at > 0) && (at <= kWrapMaxChars) && (int(wcslen(buf + at + 1)) <= kWrapMaxChars) && (widest < kHintWidth))
		{
			wcsncpy(fill.c[0], buf, size_t(at));
			fill.c[0][at] = 0;
			wcsncpy(fill.c[1], buf + at + 1, kWrapMaxChars);
			fill.c[1][kWrapMaxChars] = 0;
		}
	}
	if (n > most)
	{
		n = most;
		CeModEllipsizeLine(fill.c[n - 1], kHintWidth, Width);
	}
	const float line = float(font->GetHeight());
	for (int l = 0; l < n; l++)
	{
		const int half = Width(fill.c[l]) / 2;
		font->DrawTextWithShadow(320.f - float(half), y + line * l, colour, fill.c[l], 0, 0, 1.f, 1.f);
	}
	return n;
}

// The number of lines the text takes at the hint's width.
int		LineCount(const char *text)
{
	if (!text || !*text)
		return 0;
	static SWordWrapFill fill;
	static WCHAR buf[kHintChars + 1];
	Widen(buf, kHintChars + 1, text);
	return CeModWordWrap(fill.c, kWrapMaxLines, buf, kHintWidth, Width);
}

// The number of lines a message box takes for the text: each paragraph (a line break starts one, a blank line is one line) wrapped to the box.
int		BoxLines(const char *text)
{
	static SWordWrapFill fill;
	static WCHAR buf[1200];
	int total = 0;
	for (const char *p = text;;)
	{
		const char *end = strchr(p, '\n');
		const int length = end ? int(end - p) : int(strlen(p));
		if (!length)
			total += 1;
		else
		{
			char paragraph[1200];
			snprintf(paragraph, sizeof paragraph, "%.*s", length < 1199 ? length : 1199, p);
			Widen(buf, 1200, paragraph);
			const int wrapped = CeModWordWrap(fill.c, kWrapMaxLines, buf, kHintWidth, Width);
			total += wrapped > 0 ? wrapped : 1;
		}
		if (!end)
			return total;
		p = end + 1;
	}
}

class CCeModsMenu;
CCeModsMenu	*sMenu = NULL;
bool		sActive = false;
bool		sDetailsUp = false;			// the Details box is up: the title bar names the mod
WCHAR		sDetailsTitle[40];
bool		sInDraw = false;			// inside mList->Render: defer Act()/Focus()/Bind() so RenderList never sees mRows mutated mid-loop
bool		sPendingAct = false;
int			sPendingRow = -1;
int			sPendingAction = CEMA_NONE;
CePs2ImportStatus	sPs2ImportStatus = {CE_PS2_IMPORT_IDLE, 0, "", ""};
CePs2ImportPickStatus	sPs2PickStatus = {CE_PS2_PICK_IDLE, "", "", ""};

void	Act(int row, int action);		// below: what a row's choice does
void	FlushPendingAct()
{
	if (!sPendingAct)
		return;
	const int row = sPendingRow;
	const int action = sPendingAction;
	sPendingAct = false;
	sPendingRow = -1;
	sPendingAction = CEMA_NONE;
	if (sActive && sMenu && row >= 0 && row < sModel.mCount)
		Act(row, action);
}
void	ClearPendingAct()
{
	sPendingAct = false;
	sPendingRow = -1;
	sPendingAction = CEMA_NONE;
}
void	OpenFolder();
void	StartPs2Import();
const char	*BusyPs2Text();

//*********************************************************************************
// A mod's row: the game's own choice item (its label, its value after the colon, and the list that drops down when it is chosen). The
// value is the mod's state; the list holds what can be done with the mod. The item has no value of its own (GetValue is -1, as a cheat
// switch that cannot be read has), so the game's item calls SetValue for whichever line of the list is chosen, by a key or by a click.
// A slot shows the mod of row mRow, or nothing (mRow -1: not selectable; no height either, unless the page has more than one page: then it
// keeps its place so that the list does not move when the last page turns up with fewer mods) when the page has fewer mods than slots.
class CModRow : public CMenuMenuItem
{
public:
	CModRow() : CMenuMenuItem((EPCText)0, 3, false), mRow(-1), mBlank(false), mKeep(false), mWasExpanded(false)
	{
		mLabel[0] = 0;
		mValue = mSelection = -1;
	}

	// The row this slot shows from now on: its label is the mod's name and a colon (no space after it, as the game's rows have none), the
	// name cut where a word ends, with "...", where it is too long to end at the list's centre without crossing the frame's curved left arc.
	void	Bind(int row, bool keep, float rowY)
	{
		mRow = row;
		mKeep = keep;
		mExpanded = false;
		mWasExpanded = false;
		mValue = mSelection = -1;
		mLabel[0] = 0;
		if (row < 0)
			return;
		const float labelMax = 320.f - PortCeLabelLeftAt(FEP_CE, rowY);
		char name[80];
		CeModName(name, sizeof name, sModel.Mod(row), Shown);
		for (int length = (int)strlen(name);; length--)
		{
			char cut[96], label[100];
			CeModCut(cut, sizeof cut, name, length);
			snprintf(label, sizeof label, "%s:", cut);
			Widen(mLabel, int(sizeof(mLabel) / sizeof(mLabel[0])), label);
			if (length <= 1 || float(Width(mLabel)) <= labelMax)
				break;
		}
	}

	int		Count()
	{
		int actions[kCeModsMaxActions];
		return mRow < 0 ? 0 : sModel.Actions(mRow, actions);
	}

	// The game's item draws its label in a colour that pulses (two seconds, to black) while its value differs from the highlighted line of
	// its list: the cue of an option that has been changed and not yet accepted. Here the item has no value, so the pulse would run the whole
	// time the list is open. While the list is open the item is told that its value is the highlighted line, when it first asks (the start of
	// its drawing), and its value is made nothing again as soon as the list's lines are asked for (GetChoiceText, below) and whenever a key
	// reaches it, so that the label is steady and yet a choice is still a change when Select or a click takes it.
	virtual WCHAR	*GetText() { return mLabel; }
	virtual BOOL	IsEnabled() { return mRow >= 0; }
	virtual int		GetHeight() { return (mRow >= 0 || mKeep) ? sRowHeight : 0; }
	virtual int		GetValue() { return mExpanded ? mSelection : -1; }
	virtual int		GetNumChoices() { return Count(); }
	virtual void	Refresh() {}

	// Closed, the item draws one text after the label, the mod's state; open, the lines of its list.
	// While RenderList finishes iterating after a click cleared mExpanded, keep returning open-row action text.
	virtual WCHAR	*GetChoiceText(int n)
	{
		static WCHAR text[32];
		text[0] = 0;
		if (n == 0 && mExpanded)
			mValue = -1;
		if (mRow < 0 || mBlank)
			return text;
		int actions[kCeModsMaxActions];
		const int count = sModel.Actions(mRow, actions);
		if ((mExpanded || (sInDraw && mWasExpanded)) && n >= 0 && n < count)
			Widen(text, 32, sModel.ActionLabel(mRow, actions[n]));
		else
			Widen(text, 32, sModel.State(mRow));
		return text;
	}

	virtual void	SetValue(int choice)
	{
		int actions[kCeModsMaxActions];
		if (mRow >= 0 && choice >= 0 && choice < sModel.Actions(mRow, actions))
		{
			if (sInDraw)
			{
				if (!sPendingAct)
				{
					sPendingAct = true;
					sPendingRow = mRow;
					sPendingAction = actions[choice];
				}
			}
			else
				Act(mRow, actions[choice]);
		}
	}

	// A row that is not highlighted shows "Can't Load" in the failed state's red (highlighted, it is the focus yellow like any row): the
	// game's item draws label and value in one colour, so it is given an empty value and the word is drawn here, where it would be.
	virtual void	Render(float x, float y, BOOL selected)
	{
		if (mRow < 0)
			return;
		mBlank = !selected && !mExpanded && !sModel.CanLoad(mRow);
		mWasExpanded = mExpanded;
		CMenuMenuItem::Render(x, y, selected);
		if (mBlank)
		{
			mBlank = false;
			PLATFORM.Font(FONT_SMALL)->DrawTextWithShadow(x + PortCeValueGap(), y, kRed, GetChoiceText(-1), 0, 0, 1.f, 1.f);
		}
	}

	// Select opens the list with its first line highlighted (the game's item would open it with none, as the item has no value), or, for a
	// row whose list would have one line, does that thing. Everything else is the game's item: Left and Right open the list too, Up and
	// Down move in it, Select takes the highlighted line, Back closes it.
	virtual void	ReceiveButtonAction(CController *from_controller, int button, float val)
	{
		if (mRow < 0)
			return;
		mValue = -1;
		if (!mExpanded)
		{
			const int count = Count();
			if (button == BUTTON_FRONTEND_MENU_SELECT)
			{
				CFrontEnd::PlaySound(FES_SELECT);
				if (count < 2)
					SetValue(0);
				else
				{
					mExpanded = true;
					mSelection = 0;
				}
				return;
			}
			if (count < 2)
				return;
		}
		CMenuMenuItem::ReceiveButtonAction(from_controller, button, val);
	}

	int		mRow;
	bool	mBlank;
	bool	mKeep;
	bool	mWasExpanded;
	WCHAR	mLabel[96];
};

// A row of the list that is not a mod: its words, and whether it is there.
class CModsLine : public CMenuItem
{
public:
	CModsLine(const WCHAR *text, bool always) : CMenuItem((EPCText)0, 3), mText(text), mShown(always), mAlways(always) {}

	virtual WCHAR	*GetText() { return (WCHAR *)mText; }
	virtual BOOL	IsEnabled() { return mShown; }
	virtual int		GetHeight() { return mShown ? sRowHeight : 0; }
	virtual void	Render(float x, float y, BOOL selected)
	{
		if (mShown)
			CMenuItem::Render(x, y, selected);
	}

	const WCHAR	*mText;
	bool		mShown;
	bool		mAlways;
};

//*********************************************************************************
class CCeModsMenu : public CPauseMenu
{
public:
	CCeModsMenu();

	int		PerPage() const { return CeModsPerPage(sModel.mCount); }
	int		Pages() const { return CeModsPages(sModel.mCount); }

	// The row the list's highlighted item shows, or -1 (More Mods, Open Mods Folder, Import PS2 Level 888..., Back).
	int		SelectedRow() const
	{
		return mList->mSelected < kSlots ? mRows[mList->mSelected]->mRow : -1;
	}

	// The slots as the model and the page stand, the list centred for the number of items it shows, the highlight on an item that is there.
	void	Bind()
	{
		if (mPageIndex >= Pages())
			mPageIndex = Pages() - 1;
		const bool paged = Pages() > 1;
		int shown = 0;
		for (int slot = 0; slot < kSlots; slot++)
		{
			const int row = mPageIndex * PerPage() + slot;
			shown += (slot < PerPage() && row < sModel.mCount);
		}
		mMore->mShown = paged;
		// MenuOptionsList.cpp's Render centres its items on mY: up to twelve items use 20-pixel rows (first row at 113 for twelve), while
		// thirteen items use 18-pixel rows (first row at 116, Back at 332) so three lines of hint and the page's note stay above the help bar.
		const int items = (paged ? PerPage() + 1 : shown) + 3;
		sRowHeight = items > 12 ? 18 : 20;
		const float raised = items > 12 ? 248.f : (368.f - 10.f * float(items));
		mList->mY = raised < 300.f ? raised : 300.f;
		const float firstY = mList->mY - 0.5f * float(sRowHeight * items) - 15.f;
		for (int slot = 0; slot < kSlots; slot++)
		{
			const int row = mPageIndex * PerPage() + slot;
			const bool there = slot < PerPage() && row < sModel.mCount;
			mRows[slot]->Bind(there ? row : -1, paged && slot < PerPage(), firstY + float(sRowHeight * slot));
		}
		if (!mList->mItems.At(mList->mSelected)->IsEnabled())
			mList->mSelected = shown ? 0 : kSlots + 1;
	}

	// The highlight on the row, on whichever page it is.
	void	Focus(int row)
	{
		if (row < 0)
			row = 0;
		mPageIndex = row / PerPage();
		mList->mSelected = row % PerPage();
		Bind();
	}

	// Reads the mods again and shows the first page (the page has just been opened).
	void	Open()
	{
		ClearPendingAct();
		CePs2ImportPickPoll(&sPs2PickStatus);
		if (sPs2PickStatus.state != CE_PS2_PICK_OPEN)
		{
			CePs2ImportPickEnter();
			CePs2ImportPickPoll(&sPs2PickStatus);
		}
		CePs2ImportPoll(&sPs2ImportStatus);
		sModel.Read();
		mPageIndex = 0;
		mList->mSelected = 0;
		Bind();
		mTurned = true;
	}

	void	Close()
	{
		ClearPendingAct();
		CePs2ImportPickLeave();
		sPs2PickStatus = {CE_PS2_PICK_IDLE, "", "", ""};
		sActive = false;
		CFrontEnd::PlaySound(FES_BACK);
	}

	// One Select reaches the page as two actions in one update, the front end's and the pause menu's, in the order of the input's bindings
	// (ce_frontend.cpp, CCeMenu). The front end's is the rows' (the list hands it to the highlighted item); the pause menu's chooses More
	// Mods, Open Mods Folder, Import PS2 Level 888... or Back. So that the front end's select of the update that opened the page, or turned
	// it, is not taken by the row the highlight lands on, the page takes none until the next update (mTurned, cleared by Process); and, like
	// every page, none in its first 0.4 s.
	virtual void	ReceiveButtonAction(CController *from_controller, int button, float val)
	{
		if (FEMESSBOX.BeingDisplayed() || (PLATFORM.GetSysTimeFloat() - mOpenTime < 0.4f))
			return;
		if ((button == BUTTON_FRONTEND_MENU_SELECT) && mTurned)
			return;
		if (mList->PassToSelected(from_controller, button, val))
			return;
		switch (button)
		{
		default:
			mList->ReceiveButtonAction(from_controller, button, val);
			break;
		case BUTTON_PAUSE_MENU_SELECT:
		{
			CMenuItem *item = mList->mItems.At(mList->mSelected);
			if (item == mMore)
			{
				mPageIndex = (mPageIndex + 1) % Pages();
				mList->mSelected = 0;
				Bind();
				mList->mSelected = kSlots;			// the highlight stays on More Mods: Select, Select, Select walks the pages
				mTurned = true;
				CFrontEnd::PlaySound(FES_SELECT);
			}
			else if (item == mOpen)
			{
				mTurned = true;
				CFrontEnd::PlaySound(FES_SELECT);
				OpenFolder();
			}
			else if (item == mImportPs2)
			{
				mTurned = true;
				CFrontEnd::PlaySound(FES_SELECT);
				StartPs2Import();
			}
			else if (item->mText == GI_BACK)
				Close();
			break;
		}
		case BUTTON_FRONTEND_MENU_BACK:
			Close();
			break;
		}
	}

	// Under the list: what the highlighted row is, in a block that has the same shape on every row (at most three lines: what it says of
	// itself, what it shares with another mod, who made it) and then the page's note. Drawn by Back, the list's last item, after itself (as
	// the CE page's hints are). What describes is cream, who made it and the note are grey.
	void	DrawHints(float backY)
	{
		CDXBitmapFont *font = PLATFORM.Font(FONT_SMALL);
		const float line = float(font->GetHeight());
		CMenuItem *item = mList->mItems.At(mList->mSelected);
		const char *busy = BusyPs2Text();
		const char *note = (busy && item != mImportPs2) ? busy : sModel.Note();
		const float noteTop = kNoteFoot - line * float(LineCount(note));
		if (note)
			Lines(note, noteTop, kGrey, 2);
		float y = backY + float(sRowHeight) + line * 0.5f;
		if (item == mImportPs2)
		{
			Lines(busy ? busy : kCeModsPs2ImportHint, y, kCream, 2);
			return;
		}
		if (!sModel.mCount)
		{
			// no mod at all: how to add one
			y += line * float(Lines(kCeModsEmpty, y, kCream, 3)) + 4.f;
			Lines(kCeModsEmptyWhere, y, kGrey, 2);
			return;
		}
		if (item == mMore)
		{
			char text[80];
			snprintf(text, sizeof text, Pages() > mPageIndex + 1 ? kCeModsPageNext : kCeModsPageFirst,
					 mPageIndex + 1, Pages());
			Lines(text, y, kCream, 1);
			return;
		}
		if (item == mOpen)
		{
			Lines(kCeModsOpenHint, y, kCream, 1);
			return;
		}
		const int row = SelectedRow();
		if (row < 0)
			return;
		char text[1100], by[200], clash[320];
		sModel.ByLine(row, by, sizeof by, Shown);
		if (!sModel.CanLoad(row))
		{
			// what is wrong and what to do, then whose mod it is
			sModel.Why(row, text, sizeof text, Shown);
			const int used = Lines(text, y, kCream, 2);
			Lines(by, y + line * float(used), kGrey, 1);
			return;
		}
		sModel.Description(row, text, sizeof text, Shown);
		sModel.Clash(row, clash, sizeof clash, Shown);
		int used = Lines(text, y, kCream, clash[0] ? 1 : 2);
		used += Lines(clash, y + line * float(used), kCream, 1);
		Lines(by, y + line * float(used), kGrey, 1);
	}

	// CPauseMenu::Render for an options-style page, as the CE page draws its own (ce_frontend.cpp): the render states, then the list.
	void	Draw()
	{
		LT.SRS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		LT.SRS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		RENDERINFO.SetFogEnabled(false);
		RENDERINFO.SetUnknown2ed(false);
		RENDERINFO.STS(0, TSS_ADDRESSU, TADDRESS_CLAMP);
		RENDERINFO.STS(0, TSS_ADDRESSV, TADDRESS_CLAMP);
		LT.SRS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		LT.STS(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		LT.STS(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		LT.STS(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		LT.SRS(D3DRS_ALPHATESTENABLE, TRUE);
		LT.SRS(D3DRS_ALPHAREF, 8);
		LT.SRS(D3DRS_ALPHABLENDENABLE, TRUE);
		LT.SRS(D3DRS_ZWRITEENABLE, FALSE);
		LT.SRS(D3DRS_ZENABLE, FALSE);
		RENDERINFO.Apply();
		sInDraw = true;
		mList->Render(this);
		sInDraw = false;
		for (int slot = 0; slot < kSlots; slot++)
			mRows[slot]->mWasExpanded = false;
		LT.SRS(D3DRS_ZWRITEENABLE, TRUE);
		LT.SRS(D3DRS_ZENABLE, TRUE);
	}

	CMenuOptionsList	*mList;
	CModRow				*mRows[kSlots];
	CModsLine			*mMore, *mOpen, *mImportPs2;
	int					mPageIndex;
	bool				mTurned;
};

// The page's Back item, the list's last: after itself it draws the highlighted row's hint and the page's note. Nothing is drawn while a
// message box is shown over the list.
class CModsBack : public CMenuItem
{
public:
	CModsBack(CCeModsMenu *menu) : CMenuItem((DWORD)GI_BACK, 3), mMenu(menu) {}

	virtual int		GetHeight() { return sRowHeight; }
	virtual void	Render(float x, float y, BOOL selected)
	{
		CMenuItem::Render(x, y, selected);
		if (!FEMESSBOX.BeingDisplayed())
			mMenu->DrawHints(y);
	}

	CCeModsMenu	*mMenu;
};

CCeModsMenu::CCeModsMenu() : CPauseMenu(PORT_CE_NO_LISTS), mPageIndex(0), mTurned(false)
{
	static WCHAR title[] = L"Mods";
	static const WCHAR more[] = L"More Mods", open[] = L"Open Mods Folder", importPs2[] = L"Import PS2 Level 888...";
	mList = new (MEMTYPE_MENUITEM) CMenuOptionsList(title, 320.f, 300.f, FALSE, 0xb0000000);
	for (int slot = 0; slot < kSlots; slot++)
		mList->AddItem(mRows[slot] = new (MEMTYPE_MENUITEM) CModRow());
	mList->AddItem(mMore = new (MEMTYPE_MENUITEM) CModsLine(more, false));
	mList->AddItem(mOpen = new (MEMTYPE_MENUITEM) CModsLine(open, true));
	mList->AddItem(mImportPs2 = new (MEMTYPE_MENUITEM) CModsLine(importPs2, true));
	mList->AddItem(new (MEMTYPE_MENUITEM) CModsBack(this));
	mLists.Append(mList);
}

// What a row's choice does. A change is written at once (the model); one that cannot be made says why in the game's message box.
void	Act(int row, int action)
{
	if (!sMenu)
		return;
	int result = CEMR_DONE;
	switch (action)
	{
	case CEMA_TOGGLE:
	case CEMA_UP:
	case CEMA_DOWN:
		result = action == CEMA_TOGGLE ? sModel.Toggle(row) : sModel.Move(row, action == CEMA_UP ? -1 : 1);
		if (result == CEMR_DONE)
			sMenu->Focus(sModel.mAt);		// the highlight goes with the mod, to the place the change left it in, so it can be moved again
		else
			sMenu->Bind();
		break;
	case CEMA_DETAILS:
	{
		// the mod's name is the title bar's while its Details are up, so the box holds the by-line first; what it says of itself is cut so
		// that the box (16 lines at most) stays below the title bar and above the help bar
		static char text[2400];
		for (int chars = 400;; chars -= 40)
		{
			sModel.Details(row, text, sizeof text, Shown, chars);
			if (BoxLines(text) <= 16 || chars <= 40)
				break;
		}
		char name[80], cut[96];
		CeModName(name, sizeof name, sModel.Mod(row), Shown);
		CeModCut(cut, sizeof cut, name, 18);
		Widen(sDetailsTitle, int(sizeof(sDetailsTitle) / sizeof(sDetailsTitle[0])), cut);
		sDetailsUp = true;
		PortCeShowMessage(text, 122.f);
		break;
	}
	}
	if (action >= CEMA_PLAY)
	{
		// a level the mod adds: out of the CE page and into retail's two-player start page, as the bonus levels go; it comes back here
		const int level = sModel.PlayLevel(row, action);
		if (!level || !PortCeBonusModLevelAvailable(level))
			PortCeShowMessage(kCeModsNoLevel);
		else if (PortCeBonusStartModLevel(level))
		{
			PortCeLeaveCePage();
			sActive = false;
		}
		else
			PortCeShowMessage(kCeModsNoLevel);
		return;
	}
	if (result == CEMR_FULL)
		PortCeShowMessage(kCeModsFull);
	else if (result == CEMR_NOT_SAVED)
		PortCeShowMessage(kCeModsNotSaved);
}

// Open Mods Folder: the desktop shows the folder (made first when it is not there); where it cannot, the box says where the folder is, or,
// when something that is not a folder is named mods, that it must be renamed or removed.
void	OpenFolder()
{
	const int opened = CE_OpenModsFolder();
	if (opened > 0)
		PortCeShowMessage(kCeModsFolderOpen);
	else if (opened < 0)
		PortCeShowMessage(kCeModsFolderBlocked);
	else
	{
		char folder[1100], text[1300];
		PortCeFolderText(folder, sizeof folder, "mods");
		snprintf(text, sizeof text, "%s %s\n%s", kCeModsNoFileManager, kCeModsFolderIs, folder);
		PortCeShowMessage(text);
	}
}

const char	*BusyPs2Text()
{
	static char stageBuf[128];
	if (sPs2ImportStatus.state == CE_PS2_IMPORT_RUNNING)
	{
		snprintf(stageBuf, sizeof stageBuf, "%s", sPs2ImportStatus.stage[0] ? sPs2ImportStatus.stage : "Reading PS2 disc image...");
		return stageBuf;
	}
	if (sPs2PickStatus.state == CE_PS2_PICK_OPEN)
		return kCeModsPs2Picking;
	return NULL;
}

void	StartPs2Import()
{
	if (!PortCeModsPageOffered())
		return;
	if (sModel.mRun.off)
	{
		PortCeShowMessage(kCeModsOff);
		return;
	}
	CePs2ImportPoll(&sPs2ImportStatus);
	CePs2ImportPickPoll(&sPs2PickStatus);
	if (BusyPs2Text())
		return;
	CePs2ImportPickOpen();
	CePs2ImportPickPoll(&sPs2PickStatus);
}

void	PollPs2Import()
{
	CePs2ImportPickStatus ps{};
	CePs2ImportPickPoll(&ps);
	sPs2PickStatus = ps;
	if (ps.state == CE_PS2_PICK_CANCELLED)
	{
		CePs2ImportPickAck();
		sPs2PickStatus.state = CE_PS2_PICK_IDLE;
	}
	else if (ps.state == CE_PS2_PICK_ERROR)
	{
		if (!FEMESSBOX.BeingDisplayed())
		{
			CePs2ImportPickAck();
			sPs2PickStatus.state = CE_PS2_PICK_IDLE;
			char safe[256];
			CeModText(safe, sizeof safe, ps.message[0] ? ps.message : kCeModsNoFileManager, Shown);
			PortCeShowMessage(safe[0] ? safe : kCeModsNoFileManager);
		}
	}
	else if (ps.state == CE_PS2_PICK_READY)
	{
		CePs2ImportPickAck();
		sPs2PickStatus.state = CE_PS2_PICK_IDLE;
		CePs2ImportStart(ps.path, PortGameDir(), PortUserDir());
		CePs2ImportPoll(&sPs2ImportStatus);
	}

	CePs2ImportStatus ws{};
	CePs2ImportPoll(&ws);
	sPs2ImportStatus = ws;
	if (ws.state == CE_PS2_IMPORT_DONE && !FEMESSBOX.BeingDisplayed())
	{
		CePs2ImportAck();
		sPs2ImportStatus.state = CE_PS2_IMPORT_IDLE;
		sModel.Read();
		const int imported = sModel.RowOf("flagship-duel-ps2");
		if (imported >= 0)
			sMenu->Focus(imported);
		else
			sMenu->Bind();
		PortCeShowMessage(ws.enabled ? kCeModsPs2Imported : kCeModsPs2ImportedFull);
		CFrontEnd::PlaySound(FES_SELECT);
	}
	else if (ws.state == CE_PS2_IMPORT_FAILED && !FEMESSBOX.BeingDisplayed())
	{
		CePs2ImportAck();
		sPs2ImportStatus.state = CE_PS2_IMPORT_IDLE;
		sMenu->Bind();
		char safe[256];
		CeModText(safe, sizeof safe, ws.error, Shown);
		PortCeShowMessage(safe[0] ? safe : "Level 888 could not be imported.");
	}
	else if (ws.state == CE_PS2_IMPORT_CANCELLED)
	{
		CePs2ImportAck();
		sPs2ImportStatus.state = CE_PS2_IMPORT_IDLE;
	}
}

}

//*********************************************************************************
// The CE page's side (ce_frontend.cpp).

// Whether the hub lists the Mods row: the CE menus are on, ce.ini's mods_menu line is 1 (read once: a later edit applies at the next
// start) and this build's mod loader is on (a build with it off could change nothing a game would use).
bool	PortCeModsPageOffered()
{
	static int on = -1;
	if (on < 0)
		on = (PortCeMenus() && !PortModsPlatformOff() && CE_SettingGetBool("mods_menu", 1) == 1) ? 1 : 0;
	return on == 1;
}

void	PortCeModsPageOpen()
{
	if (!PortCeModsPageOffered())
		return;
	if (!sMenu)
		sMenu = new (MEMTYPE_MENUITEM) CCeModsMenu();
	CPauseMenu::mOptionsPage = true;
	sMenu->Activate(0);
	sMenu->Open();
	sActive = true;
	fprintf(stderr, PORT_LOG_PREFIX "mods page: opened (%d listed)\n", sModel.mCount);
}

static bool	Active()
{
	return sActive && sMenu;
}

// The page's input while the Mods page is open; false when it is not, and the CE page's own menu takes the input.
bool	PortCeModsPageButton(SINT button, float val)
{
	if (!Active())
		return false;
	FlushPendingAct();
	if (!Active())
		return false;
	sMenu->ReceiveButtonAction(NULL, button, val);
	return true;
}

// A new update: flush any deferred dropdown click action (after RenderList returned), poll PS2 import, and take select again.
void	PortCeModsPageProcess()
{
	FlushPendingAct();
	if (Active())
		PollPs2Import();
	else
		CePs2ImportPoll(&sPs2ImportStatus);
	if (sMenu)
		sMenu->mTurned = false;
}

// Draws the Mods page in the CE page's frame, as CFEPCe::Render draws its own lists: the borders, the list (not behind a message box,
// which is translucent), the title bar (with the mod's name while its Details are up), the help line and the small logo. False when the
// Mods page is not open: nothing was drawn.
bool	PortCeModsPageRender(float transition, EFrontEndPage dest)
{
	if (!Active())
		return false;
	static WCHAR title[] = L"Mods";
	if (!FEMESSBOX.BeingDisplayed())
		sDetailsUp = false;
	FRONTEND.DrawSlidingTextBordersAndMask(transition, dest);
	if (!FEMESSBOX.BeingDisplayed())
		sMenu->Draw();
	FRONTEND.DrawTitleBar(sDetailsUp ? sDetailsTitle : title, transition, dest);
	FRONTEND.GetCommonPage()->RenderHelpText(1, transition);
	FRONTEND.GetCommonPage()->RenderSmallBEALogo(RangeTransition(transition, 0.75f, 1.f));
	return true;
}

// The front end is back from a level a mod adds that the Mods page started (ce_frontend.cpp, as the CE page opens): the page is open again, that
// mod's row highlighted. False when the page is not offered.
bool	PortCeModsPageReturn(int level)
{
	if (!PortCeModsPageOffered())
		return false;
	PortCeModsPageOpen();
	const int row = sModel.ReturnRow(level);
	if (row >= 0)
		sMenu->Focus(row);
	return true;
}

// The CE page is going: so is this one.
void	PortCeModsPageShutdown()
{
	ClearPendingAct();
	CePs2ImportPickLeave();
	CePs2ImportCancel();
	sPs2ImportStatus = {CE_PS2_IMPORT_IDLE, 0, "", ""};
	sPs2PickStatus = {CE_PS2_PICK_IDLE, "", "", ""};
	SAFE_DELETE(sMenu);
	sActive = false;
	sDetailsUp = false;
}

// The main menu is being drawn (ce_frontend.cpp, PortCeMainRows). Once in a process, a second after the main menu first shows and with no
// other message up: when a mod that ce.ini enables did not load, the game's message box says how many and where to see why, so that a mod
// is never quietly left out. Only where the Mods page is offered (the box names it); nothing is asked of the loader anywhere else.
void	PortCeModsPageMainMenu()
{
	static int state = 0;			// 0 not seen, 1 waiting for its moment, 2 done
	static float since = 0.f;
	if (state == 2)
		return;
	if (state == 0)
	{
		state = PortCeModsPageOffered() ? 1 : 2;
		since = PLATFORM.GetSysTimeFloat();
		return;
	}
	if ((PLATFORM.GetSysTimeFloat() - since < 1.f) || FEMESSBOX.BeingDisplayed() || (FRONTEND.GetCurrentPage() != FEP_MAIN))
		return;
	state = 2;
	const int refused = PortModsRefusedAtStart();
	if (refused <= 0)
		return;
	char text[120];
	if (refused == 1)
		snprintf(text, sizeof text, "%s", kCeModsNoticeOne);
	else
		snprintf(text, sizeof text, kCeModsNoticeMany, refused);
	PortCeShowMessage(text);
	CFrontEnd::PlaySound(FES_SELECT);
}

#endif
