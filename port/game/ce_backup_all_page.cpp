// SPDX-License-Identifier: GPL-3.0-only
// Back Up All Careers (an Extras page): a verified set in the backup folder
// shared with Back Up Career and Backup Preview. The source files are only
// read. Back Up Now is the one action; the storage
// call is made on this thread, once, after a frame showing Working has been
// presented (../platform/common/ce_full_backup_ui.h). Backup Preview lists the
// new set beside the per-career sets and says what it holds.
//
// The page exists only on the front end's Extras pages (ce_extras.cpp closes them
// when the Onslaught CE page is not the active page, so never while a level runs)
// and only where the CE menus do (never in a replay, a recording or the demo). Its
// gate is asked again from inside the storage call.
#ifdef CE_VERSION
#include "common.h"
#include "ce_extras.h"
#include "ce_name_text.h"
#include "../platform/common/ce_career_backup.h"
#include "../platform/common/ce_full_backup_ui.h"
#include "../platform/common/ce_record_mode.h"
#include "ce_policy.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" int CE_SettingGetText(const char *, char *, int);
extern "C" unsigned PortPresentCount(void); // finished Presents (d3d9hooks.cpp)
void PortCeBackupWhen(char *out, size_t cap, const char *text, bool dateOnly); // ce_backup_preview.cpp
int PortUserFileState(const char *rel); // port/platform/<target>: 1 the file is there, 0 none, -1 not known
const char *PortUserDir();
const char *PortGameDir();
bool PortCeMenus();
namespace {
CeBackupStatus folderView{}; // the folder choice, shared with Back Up Career's chooser
CeFullBackupDisplay flow{};
int careers = -1, options = -1;
bool allowed = false, workRows = false, reshow = false;
CeFullBackupPhase shownPhase = CE_FULL_BACKUP_IDLE;
// No editor, museum or project has the careers fenced, no recording or replay
// tape, and the Extras pages are showing (only on the front end).
bool permit() {
  return CePolicyCareerFilesAllowed(true);
}
void plain(WCHAR *dst, int n, const char *s) { PortCeExtrasWiden(dst, n, s); }
void widenUtf8(WCHAR *dst, int n, const char *s) { CeDecodeName(dst, n, s, true); }
void leafOf(char *out, size_t cap, const char *path) {
  if (!cap)
    return;
  out[0] = 0;
  if (!path || !*path)
    return;
  size_t end = strlen(path);
  while (end > 1 && (path[end - 1] == '/' || path[end - 1] == '\\')) {
    if (end == 3 && path[1] == ':')
      break;
    --end;
  }
  if ((end == 1 && (path[0] == '/' || path[0] == '\\')) ||
      (end == 3 && path[1] == ':' && (path[2] == '/' || path[2] == '\\'))) {
    snprintf(out, cap, "%.*s", int(end), path);
    return;
  }
  size_t start = end;
  while (start > 0 && path[start - 1] != '/' && path[start - 1] != '\\')
    --start;
  if (start == end) {
    snprintf(out, cap, "%c", path[0]);
    return;
  }
  snprintf(out, cap, "%.*s", int(end - start), path + start);
}
void count() {
  careers = allowed ? PortCeCareerCount() : -1;
  options = allowed ? PortUserFileState("defaultoptions.bea") : -1;
}
void refresh() {
  CeBackupPoll(&folderView);
  CeFullBackupUiRead(&flow);
}
// The rows of each step. The offer: Back Up Now first (what the page is for),
// Choose Folder, the folder ("Folder", its name or "Not chosen"), what goes in, and Back last.
enum Act { A_NONE, A_NOW, A_CHOOSE, A_BACK, A_DONE };
struct Line {
  const char *left;
  char right[24];
  int tone, act;
  bool dim, folder;
};
Line lines[8];
int lineCount = 0;
Line &add(const char *left, const char *right, int act = A_NONE) {
  Line &l = lines[lineCount < 8 ? lineCount++ : 7];
  memset(&l, 0, sizeof(l));
  l.left = left;
  snprintf(l.right, sizeof(l.right), "%s", right);
  l.act = act;
  return l;
}
// The folder chooser is open (Back Up Career's, shared): nothing starts meanwhile.
bool picking() { return folderView.state == CE_BACKUP_PICKING; }
void build() {
  lineCount = 0;
  if (!allowed) {
    add("Back", "", A_BACK);
    return;
  }
  char number[16];
  switch (flow.phase) {
  case CE_FULL_BACKUP_IDLE: {
    Line &now = add("Back Up Now", "", A_NOW);
    now.dim = !folderView.folder[0] || careers == 0 || picking();
    add("Choose Folder", "", A_CHOOSE).dim = picking();
    add("", "").folder = true;
    snprintf(number, sizeof(number), "%d", careers);
    add("Listed careers", careers >= 0 ? number : "Unreadable");
    add("Options file", options == 1 ? "Included" : options == 0 ? "None" : "Unknown");
    add("Back", "", A_BACK);
    return;
  }
  case CE_FULL_BACKUP_WORKING:
    add("Working", "Please wait").dim = true;
    return;
  case CE_FULL_BACKUP_DONE: {
    const bool made = flow.outcome == CE_FULL_BACKUP_OUT_COMPLETE;
    const bool unsure = flow.outcome == CE_FULL_BACKUP_OUT_UNCERTAIN;
    Line &head = add(made ? "Backup verified" : unsure ? "Backup not confirmed" : "Not backed up",
                     made ? "Done" : unsure ? "Check" : "Refused");
    head.tone = made ? CE_TONE_GOOD : CE_TONE_BAD;
    if (flow.set[0])
      add("", "").folder = true;
    if (made) {
      snprintf(number, sizeof(number), "%d", flow.careersCopied);
      add("Careers copied", number);
      snprintf(number, sizeof(number), "%d", flow.filesSkipped);
      add("Save files skipped", number);
      add("Options file", flow.optionsCopied ? "Included" : "None");
    } else {
      add("Your careers", "Unchanged");
    }
    add("Back", "", A_DONE);
    return;
  }
  }
}
void focus(int row) {
  reshow = true;
  PortCeExtrasShow(XP_BACKUP_ALL, row);
  reshow = false;
}
void sync() {
  refresh();
  build();
  if (flow.phase != shownPhase) {
    shownPhase = flow.phase;
    if (flow.phase == CE_FULL_BACKUP_DONE && lineCount > 0)
      focus(lineCount - 1);
  }
}
void open() {
  if (reshow)
    return;
  allowed = permit();
  workRows = false;
  char folder[4096] = {};
  if (allowed)
    CE_SettingGetText("career_backup_folder", folder, sizeof(folder));
  CeBackupEnter(folder);
  CeFullBackupUiOpen(PortUserDir(), PortGameDir());
  count();
  refresh();
  shownPhase = flow.phase;
  build();
}
void close() {
  CeFullBackupUiLeave();
  CeBackupLeave();
  memset(&flow, 0, sizeof(flow));
  shownPhase = CE_FULL_BACKUP_IDLE;
  lineCount = 0;
  workRows = false;
}
void update() {
  if (allowed && !permit()) {
    close();
    allowed = false;
  }
  // In Working this makes the storage call, and only once a Present has
  // finished since draw() saw the Working rows drawn.
  if (allowed) {
    const CeFullBackupPhase before = flow.phase;
    CeFullBackupUiPump(PortPresentCount(), permit);
    refresh();
    if (before == CE_FULL_BACKUP_WORKING && flow.phase == CE_FULL_BACKUP_DONE)
      count();
  }
  sync();
}
// Called by the list box after it drew this frame's rows and hint.
void draw(float) {
  if (allowed && flow.phase == CE_FULL_BACKUP_WORKING && workRows)
    CeFullBackupUiDrawn(PortPresentCount());
  workRows = false;
}
int rows() { return lineCount; }
void row(int i, SCeListRow *out) {
  if (i < 0 || i >= lineCount)
    return;
  const Line &l = lines[i];
  if (l.folder && flow.phase == CE_FULL_BACKUP_DONE && flow.set[0]) {
    char when[96], text[160];
    PortCeBackupWhen(when, sizeof(when), flow.set, false);
    snprintf(text, sizeof(text), "Set %s", when);
    widenUtf8(out->mLeft, 80, text);
    PortCeExtrasInFont(out->mLeft);
    out->mTone = CE_TONE_DIM;
    plain(out->mRight, 24, l.right);
  } else if (l.folder) {
    // The chosen folder, labelled like the rows under it: "Folder" on the left, its name (or "Not chosen") on the right,
    // so a refusal for want of a folder never comes as a surprise. A name too long for the column ends in "...".
    char leafBuf[256];
    const char *leaf = "Not chosen";
    if (folderView.folder[0]) {
      leafOf(leafBuf, sizeof(leafBuf), folderView.folder);
      leaf = leafBuf[0] ? leafBuf : folderView.folder;
    }
    WCHAR wide[160];
    widenUtf8(wide, 160, leaf);
    PortCeExtrasInFont(wide);
    int len = 0;
    while (wide[len])
      ++len;
    if (len < 24) {
      for (int k = 0; k <= len; ++k)
        out->mRight[k] = wide[k];
    } else {
      for (int k = 0; k < 20; ++k)
        out->mRight[k] = wide[k];
      out->mRight[20] = L'.';
      out->mRight[21] = L'.';
      out->mRight[22] = L'.';
      out->mRight[23] = 0;
    }
    plain(out->mLeft, 80, "Folder");
  } else {
    plain(out->mLeft, 80, l.left);
    plain(out->mRight, 24, l.right);
  }
  if (!l.folder)
    out->mTone = l.tone;
  out->mDim = l.dim;
  if (flow.phase == CE_FULL_BACKUP_WORKING)
    workRows = true;
}
void hint(int i, WCHAR *help, WCHAR *extra, int n) {
  if (!allowed) {
    plain(help, n, "Backups are unavailable in this session.");
    plain(extra, n, "Nothing was written.");
    return;
  }
  if (flow.phase != CE_FULL_BACKUP_IDLE) {
    plain(help, n, flow.message);
    plain(extra, n, flow.detail);
    return;
  }
  if (picking()) {
    plain(help, n, folderView.message);
    plain(extra, n, "You can go back at any time.");
    return;
  }
  if (i < 0 || i >= lineCount)
    return;
  const Line &l = lines[i];
  if (l.act == A_NOW) {
    plain(help, n, flow.message);
    plain(extra, n, flow.detail);
  } else if (l.act == A_CHOOSE) {
    plain(help, n, "Choose a folder outside your game and careers.");
    plain(extra, n, folderView.state == CE_BACKUP_ERROR ? folderView.message : "");
  } else if (l.folder) {
    plain(help, n, "Your backups go into this folder.");
    plain(extra, n, "Choose Folder changes it.");
  } else if (!strcmp(l.left, "Listed careers")) {
    plain(help, n, "These careers are listed in Load Game.");
    plain(extra, n, "A matching CE save takes priority over the original game copy.");
  } else if (!strcmp(l.left, "Options file")) {
    plain(help, n, options == 1 ? "Your options file goes into the set too."
                   : options == 0 ? "There is no options file to include."
                                  : "CE could not check your options file.");
    plain(extra, n, "ce.ini is not part of the set.");
  } else if (l.act == A_BACK) {
    plain(help, n, "Return to Extras without making a backup.");
  }
}
bool select(int i) {
  if (i < 0 || i >= lineCount)
    return false;
  const int act = lines[i].act;
  bool did = false;
  if (act == A_BACK) {
    PortCeBackupAllBack();
    return true;
  }
  if (act == A_DONE) {
    CeFullBackupUiAcknowledge();
    PortCeBackupAllBack();
    return true;
  }
  if (!allowed)
    return false;
  if (act == A_CHOOSE && flow.phase == CE_FULL_BACKUP_IDLE && !picking()) {
    CeBackupChoose();
    did = true;
  } else if (act == A_NOW && flow.phase == CE_FULL_BACKUP_IDLE && !picking()) {
    CeBackupPoll(&folderView);
    count();
    const CeFullBackupRequest request = {folderView.folder, careers,
                                         folderView.state == CE_BACKUP_OTHER, permit};
    CeFullBackupUiStart(&request);
    did = true;
  }
  sync();
  return did;
}
const WCHAR *empty() { return L""; }
const SCeListPage page = {L"Back Up All Careers", rows, row, hint, select, empty, open, close, update,
                          draw, 0.78f, 0};
} // namespace
const SCeListPage *PortCeBackupAllPage() { return &page; }
#endif
