#pragma once
#include "cJSON.h"
#include "audio.h"
#include "menu_types.h"
#include "menu_shapes.h"
#include "list.h"
#include "menu_envelope.h"
#include <stdbool.h>
#include "menu_shapes.h"
#include "menutft_utils.h"
#include "tft.h"
#include "menu_types.h"
#include "timer_utils.h"
#include "menu_utils.h"

//Printing menu functions
void menuTFTPrintMenu(const char *const *items, const int* n_items);
void menuTFTPrintMenuH(const char *const *items, const int* n_items);
void menuTFTPrintMenuHSpaced(const char *const *items, const int* n_items);
void menuTFTPrintMainMenus();
void menuTFTPrintAbout(int page, bool full);   // page 0: the module, 1: the system
void menuTFTPrintVoiceMenu();
void menuTFTPrintADSRMenu();
void menuTFTPrintPlaymodeMenu();
void menuTFTPrintMatrixMenu(const matrix_ui_row_t *matrix);
void menuTFTPrintSettings(const cJSON *data);
void menuTFTPrintPresetMenu(const char *const *items, const int* n_items);
void menuTFTPrintPresetLayout();
void menuTFTPrintPresetList(cJSON* bank, print_ids_t action);
void menuTFTPrintBankList(list_t* list, print_ids_t action);
void menuTFTPrintUserFileMenu();


//Selecting menu item functions
void menuTFTSelectMenuItem(int* activeSlot, int selected, const char *const *items, const int* n_items);
void menuTFTSelectMenuItemH(int* activeSlot, int selected, const char *const *items, const int* n_items);
void menuTFTSelectMenuItemHSpaced(int* activeSlot, int selected, const char *const *items, const int* n_items);
void menuTFTSelectMainMenu(int, int);
void menuTFTSelectVoiceMenu(int, int);
void menuTFTSelectMatrixItem(int active, int select, int column);
void menuTFTSelectPreset(int* activeSlot, cJSON* rootArray, int selected);
void menuTFTSelectPresetBank(int* activeSlot, list_t* list, int selected);


//Print parameter values
void menuTFTPrintVoiceValues(const param_data_t* data, int vid, const effect_data_t *fx, int);
void menuTFTPrintSourceSound(int vid);
void menuTFTPrintVoiceSound(int vid, int source);
void menuTFTPrintVoiceEnvelope(const char *name);
void menuTFTPrintDistortionValues(param_data_t* data, int);
void menuTFTPrintFilterValues(filter_data_t* data, int);
int filterShapeSid(const filter_data_t *d);
void menuTFTFilterGraph(const filter_data_t *d, float live_hz, bool all);   // all: the whole graph
void menuTFTPrintMacroValues(macro_osc_data_t* data, int);
void menuTFTPrintValueFit(int row, const char *text);
void menuTFTWormValuesPage(const char *title);
void menuTFTWormValueText(const char *name, const char *value, int selected);
void menuTFTWormBar(int i, int n, int value, int current, int selected);
void menuTFTPrintWormValues(const param_data_t* data, int, bool two);
void menuTFTPrintPlaymodeValues(play_state_data_t* data, int);
#define MATRIX_SHOWN 10          // the matrix page's rows; more scroll
// the page has n rows, rows[0..n-1] of matrix (kept); the functions below take a place in them
bool menuTFTMatrixShow(int row, const uint8_t *rows, int n);
void menuTFTPrintMatrixAmount(const matrix_ui_row_t* matrix, int);
// a list with up to three lines about the selected entry below it
void menuTFTPrintNameListInfo(const char *title, const char *const *names, int count, int sel, const char *const info[3]);
void menuTFTPrintPageTitle(const char *title);
void menuTFTPrintValueAt(int row, const char *text);   // a page's value at row  // the same for Delay and External In
void menuTFTPrintVoiceTitle(int vid);     // which voice a voice's page sets, at the right of its first row
// the Live page: a preset line, and a column of cells (label, value, bar) for each voice.
// frame: 0 none, 1 the cursor, 2 selected; full: 0 to 1000; all: the label too
void menuTFTLiveClear(void);
void menuTFTLiveMeter(float peak_l, float peak_r, bool all);
void menuTFTClipTick(void);         // each EV_TIMER_REPEATING_FAST: CLIP in the clock's place
void menuTFTLivePreset(const char *text, const char *right, int frame, bool alert);
void menuTFTLiveVoice(int vid, const char *sound);
void menuTFTLiveCell(int vid, int row, const char *label, const char *value, int full, bool off, int frame, bool all);
void menuTFTCutoffText(int cutoff, char *t, size_t n);
void menuTFTPrintPlayPreset(const char *name, int unsaved, int tape);   // the play screen's last line; tape: it has the trigger buttons
void menuTFTUpdateSampleLabel(int v, const param_data_t *data);    // the play screen: the voice's sound
void menuTFTUpdateMacroModel(int v);     // the play screen: the model a CV picked
#define MATRIX_CV_W 38
void menuTFTPrintMatrixCV(int row, int w);     // CV Matrix: the live CV's bar, 0 to MATRIX_CV_W
void menuTFTPrintMatrixDestination(const matrix_ui_row_t* matrix);
void menuTFTPrintRowValue(int row, const char *text);       // a value; a title at the right of row 0 stays
void menuTFTPrintDelayValues(const delay_data_t* data, float bpm, const int *sends, int r);
void menuTFTPrintExtInValues(const effect_data_t *fx, int);


//Additional UI
void menuTFTPrintTime(void);
void menuTFTPrintTimezone(const char *const *items, const int* n_items, const char *label);
void menuTFTPrintSettingValue(const char *const *items, const int* n_items, const char *row, const char *label);
void menuTFTPrintRecordMeter(int first_row, float peak_l, float peak_r, int force);
void menuTFTPrintRecordStatus(int first_row, const char *text, int error);
// Rec > Edit
#define WAVE_COLS 312          // waveform columns, from x = WAVE_X0
#define WAVE_X0   4
#define WAVE_INFO_ROW 8        // first text row below the waveform
// Tape: lane 0 the ruler, 1 and 2 the tracks, WAVE_COLS columns; only what changed is drawn, all: everything.
// level: of the sound in each column, 1 to 255, 0 not known (NULL: none)
enum { TAPE_K_NONE, TAPE_K_CLIP, TAPE_K_CLIP_START, TAPE_K_REC, TAPE_K_PLAY, TAPE_K_MUTE, TAPE_K_BEAT, TAPE_K_BAR, TAPE_K_LOOP };
// lane 0: the ruler, 1 to TAPE_LANES: the tracks
#define TAPE_LANES 4
void menuTFTTapeMeter(float peak, bool all);     // a bar along the screen's lower edge (1: full scale)
void menuTFTTapeTarget(int tracks);        // a bit each      // the bar beside the track that Rec goes to
void menuTFTTapeLane(int lane, const uint8_t *col, const uint8_t *level, bool all);
void menuTFTPrintNameList(const char *title, const char *const *names, int count, int sel);
void menuTFTPrintLine(int row, const char *text, int error);
void menuTFTPrintWave(const char *name, const int16_t *mins, const int16_t *maxs, int cursor, int full);
void menuTFTWaveColumn(int col, const int16_t *mins, const int16_t *maxs, int cursor);
// per column: inside the start-end range, outside it, a slice marker, start or end
enum { WAVE_K_IN, WAVE_K_OUT, WAVE_K_SLICE, WAVE_K_EDGE };
void menuTFTWaveMarks(const uint8_t *kinds, int play_col);    // play_col -1: no playhead
void menuTFTPrintChoice(int row, const char *text, int selected);
void menuTFTPrintPlaymodeIndicators(int vid, const play_state_data_t* data, bool all);
void menuTFTPrintPlaymodeSlice(int vid, bool all);     // all false: only what has changed
void menuTFTPrintADSRCurve(env_data_t* data);
void menuTFTPrintMatrixRowIndicator(int select, int row);
void menuTFTInitAdsrCurve();
void menuTFTPrintCurrentSettings(param_data_t*);
void menuTFTPrintCurrentPresetSettings(char* title, char* data);
void menuTFTFeedbackMenuItemHSpaced(int *cnt, int* pos, const char *const *items, const int* n_items, int state);

//Utility
void menuTFTUpdateProgress(char *text, int progress);
int menuTFTHighlightNextEl();
int menuTFTHighlightPrevEl();
void menuTFTPrintFileBrowser(int currentFile, int maxFiles, const cJSON* desc);
void menuTFTPrintDecoding();
void menuTFTAnimateFileBrowser(const cJSON* desc);
int printSubStringIfTooWide(char *s, int x, int y, int pos);
void menuTFTUpdatePlayState();
void menuTFTPrintInputError(char*);
void menuTFTClearListItem(int* activeSlot);

void menuTFTPrintMessage(const char *line1, const char *line2, const char *line3);
int menuTFTPrintSearchResults(list_t *results);

// rows of an item list that have no effect now: drawn dim, still selectable (bit n: row n)
void menuTFTSetDimRows(const char *const *items, uint32_t rows);
// long lines that do not fit scroll while they show; a turn or press stops them
void menuTFTScrollStop(void);
void menuTFTListForget(void);      // the next list drawing draws it whole
bool menuTFTScrolling(void);
void menuTFTScrollTick(void);       // the UI task, every 50 ms or so while menuTFTScrolling()
void menuTFTPrintRowLabel(const char *const *items, int row);
