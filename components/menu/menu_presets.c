// The Preset, Banks and Live pages
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "menu_priv.h"
#include "audio.h"
#include "esp_log.h"
#include "fileio.h"
#include "menu_config.h"
#include "menu_items.h"
#include "menu_utils.h"
#include "preset.h"
#include "testharness.h"
#include "textentry.h"
#include "timer_utils.h"
#include "ui_events.h"

int preset_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PRESET_P, M_PRESET_B};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0;
    
    switch(event){
        case EV_ENTERED_MENU:
            //ESP_LOGI("PRESET", "Entered preset top level menu");
            menuTFTPrintMenuH(preset_menus, &n_preset_menus);
            menuTFTSelectMenuItemH(&menu_state_current, 0, preset_menus, &n_preset_menus);
            break;
        case EV_FWD:
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItemH(&menu_state_current, 0, preset_menus, &n_preset_menus);
            break;
        case EV_BWD:
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItemH(&menu_state_current, 0, preset_menus, &n_preset_menus);
            break;
        case EV_SHORT_PRESS:
            return menu_states[menu_state_current];
            break;
        case EV_LONG_PRESS:
            menu_state_current = 0;
            savePresetConfig(current_preset_name, current_bank);
            menuTFTFlushMenuDataRect();
            return M_MAIN;
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu
}

// The lists of presets and banks are read when the timer of the press that opened the page
// ends (UI_LIST_MS after it at the latest), or by a press that comes before it.
static void load_preset_list(cJSON **root, cJSON **bank){
    if(*root != NULL) return;
    *root = getBankRoot(current_bank);
    *bank = cJSON_GetObjectItemCaseSensitive(*root, "bank");
    if(*root == NULL) menuTFTPrintInputError("Error reading bank file");
    else menuTFTPrintPresetList(*bank, PRINT_FAST);
}

// The banks on the card, by name: saving one gives its file a new place in the directory
list_t *read_banks(void){
    list_t *l = list_create();
    getFilesInDir(l, "/sdcard/banks", ".JSN");
    for(list_item_t *a = list_get_item(l, 0); a != NULL; a = a->next)       // (a handful)
        for(list_item_t *b = a->next; b != NULL; b = b->next)
            if(strcasecmp(b->value, a->value) < 0){
                void *v = a->value;
                a->value = b->value;
                b->value = v;
            }
    return l;
}

static void load_bank_list(list_t **file_list){
    if(*file_list != NULL) return;
    *file_list = read_banks();
    menuTFTPrintBankList(*file_list, PRINT_FAST);
}

// Preset and Banks: a question in place of the list before something is lost. It starts on
// No; turning chooses, a press answers, a long press is No.
static bool ask_open, ask_yes, ask_note;       // ask_note: only a message, any action closes it
static char ask_text[48], ask_do[48];

static void ask_show(void){
    char yes[56];
    snprintf(yes, sizeof(yes), "Yes, %s", ask_do);
    menuTFTPrintLine(3, ask_text, 1);       // rows 3-5: the list's first
    if(ask_note){
        menuTFTPrintLine(4, ask_do, 0);
        TH_BROWSER(ask_text, 0, 0);
        return;
    }
    menuTFTPrintChoice(4, "No", !ask_yes);
    menuTFTPrintChoice(5, yes, ask_yes);
    TH_BROWSER(ask_text, ask_yes, 2);
}

static void ask(const char *what, const char *name, const char *yes){
    snprintf(ask_text, sizeof(ask_text), name[0] ? "%s %s?" : "%s%s?", what, name);
    snprintf(ask_do, sizeof(ask_do), "%s", yes);
    ask_open = true;
    ask_yes = ask_note = false;
    menuTFTPrintPresetList(NULL, PRINT_CLEAR);
    ask_show();
}

// why something was not done, in place of the list until the next action
static void ask_tell(const char *what, const char *how){
    menuTFTScrollStop();
    menuTFTListForget();
    snprintf(ask_text, sizeof(ask_text), "%s", what);
    snprintf(ask_do, sizeof(ask_do), "%s", how);
    ask_open = ask_note = true;
    ask_yes = false;
    menuTFTPrintPresetList(NULL, PRINT_CLEAR);
    ask_show();
}

// an event while the question is open: -1 still open, else answered: 1 yes, 0 no
static int ask_event(int event){
    switch(event){
        case EV_FWD:
        case EV_BWD:
            if(ask_note){
                ask_open = false;
                TH_BROWSER("", 0, 0);
                return 0;
            }
            ask_yes = event == EV_FWD;
            ask_show();
            return -1;
        case EV_SHORT_PRESS:
        case EV_LONG_PRESS:
            ask_open = false;
            TH_BROWSER("", 0, 0);
            return event == EV_SHORT_PRESS && ask_yes;
        default:
            return -1;
    }
}

// changes that loading a preset would lose: not right after a Reset, which was confirmed
static bool changes_to_lose(void){
    return menuPresetUnsaved() && settings_hash() != reset_hash;
}


// a preset of current_bank: its sounds, then its settings. false: a sound is missing or was not
// stored; load_said and load_how tell
static char load_said[48];
static const char *load_how;

static bool load_preset(cJSON *preset){
    int missing;
    char name[24];
    const bool stored = load_sounds(preset, &missing, name, sizeof(name));
    loadParams(preset);
    const bool kept = savePresetConfig(current_preset_name, current_bank);     // the one in use after a restart
    if(stored && !missing && kept) return true;
    if(stored && !missing){
        snprintf(load_said, sizeof(load_said), "Loaded, but not for the next start");
        load_how = "The card cannot be written";
        return false;
    }
    snprintf(load_said, sizeof(load_said), !stored ? "Its sounds are not loaded" :
             missing == 3 ? "Its two sounds are not on the card" : "Not on the card: %s", name);
    load_how = !stored ? "The card cannot be written" : missing == 3 ? "The voices keep theirs" :
               missing == 1 ? "Voice 1 keeps its sound" : "Voice 2 keeps its sound";
    return false;
}

// the same from the Presets and Banks pages
static void load_preset_page(cJSON *preset){
    const bool ok = load_preset(preset);
    fb_state = ok ? MS_SUCCESS : MS_ERROR;
    setTimerTopmenuFeedback(250, menu_ev_queue);
    if(_ms->active_item->id == M_PRESET_P) print_current_preset();
    if(!ok) ask_tell(load_said, load_how);
}

// ---- Live: the main screen, held ----
// The preset, and for each voice Volume, Cutoff, Delay and Reverb Send with a bar. Turning goes
// through them, a press selects one, turning changes it. The preset: turning only chooses, a
// press loads it (a second one, when changes are not saved) and stays there for the next.
enum { LIVE_VOLUME, LIVE_CUTOFF, LIVE_DELAY, LIVE_REVERB, LIVE_ROWS };
#define LIVE_ITEMS (1 + 2 * LIVE_ROWS)
static struct { int pos, at; bool selected, sure, star; names_t names; } live;

static int live_frame_of(int pos){
    return pos != live.pos ? 0 : live.selected ? 2 : 1;
}

static void live_preset_show(const char *say){
    char text[64], right[24] = "";
    live.star = menuPresetUnsaved();
    const bool choosing = live.pos == 0 && live.selected && live.names.count > 0;
    const char *name = choosing ? live.names.items[live.at] : current_preset_name;
    if(say != NULL) snprintf(text, sizeof(text), "%s", say);
    else snprintf(text, sizeof(text), "Preset: %s%s", name, strcmp(name, current_preset_name) == 0 && live.star ? "*" : "");
    if(choosing && say == NULL) snprintf(right, sizeof(right), "%d of %d", live.at + 1, live.names.count);
    menuTFTLivePreset(text, right, live_frame_of(0), say != NULL);
    TH_BROWSER(say != NULL ? say : name, choosing ? live.at : 0, live.names.count);
}

static void live_cell(int pos, bool all){
    const int v = (pos - 1) / LIVE_ROWS, row = (pos - 1) % LIVE_ROWS;
    const param_data_t *d = &data[v];
    const char *label;
    char value[16];
    int full;
    bool off = false;
    switch(row){
        case LIVE_VOLUME:
            label = "Volume";
            snprintf(value, sizeof(value), "%d %%", d->volume);
            full = d->volume * 5;
            break;
        case LIVE_CUTOFF:
            off = !d->filter.is_active;
            label = off ? "Filter off" : "Cutoff";
            menuTFTCutoffText(d->filter.cutoff, value, sizeof(value));
            full = d->filter.cutoff * 1000 / 511;
            break;
        case LIVE_DELAY:
            off = !effectData.delay.is_active;
            label = off ? "Delay off" : "Delay";
            snprintf(value, sizeof(value), "%d %%", d->delay_send);
            full = d->delay_send * 10;
            break;
        default:
            off = !effectData.reverb.is_active;
            label = off ? "Reverb off" : "Reverb";
            snprintf(value, sizeof(value), "%d %%", effectData.reverb.send[v]);
            full = effectData.reverb.send[v] * 10;
    }
    menuTFTLiveCell(v, row, label, value, full, off, live_frame_of(pos), all);
}

static void live_meter(bool all){
    float l, r;
    audioOutPeaks(&l, &r);
    menuTFTLiveMeter(l, r, all);
}

void live_draw(const char *say){
    cJSON *cfg = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    for(int v = 0; v < 2; v++){
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(cfg, "slots"), v), "name");
        menuTFTLiveVoice(v, data[v].macro.source != VOICE_SOURCE_SAMPLE ? source_items[data[v].macro.source] : cJSON_IsString(name) ? name->valuestring : "");
    }
    cJSON_Delete(cfg);
    for(int i = 1; i < LIVE_ITEMS; i++) live_cell(i, true);
    live_preset_show(say);
    live_meter(true);
}

static void live_item(int pos){         // its frame has changed
    if(pos == 0) live_preset_show(NULL);
    else live_cell(pos, false);
}

static void live_turn(int dir){
    const int v = (live.pos - 1) / LIVE_ROWS;
    int steps;
    switch((live.pos - 1) % LIVE_ROWS){
        case LIVE_VOLUME:
            for(steps = encoderSteps(SID_VOLUME); steps > 0; steps--)
                (dir > 0 ? incParamValue : decParamValue)(&data[v], SID_VOLUME, v, v ? &pbs_state_v1 : &pbs_state_v0, matrix,
                                                         v ? playbackspeed_state_queue_v1 : playbackspeed_state_queue_v0);
            break;
        case LIVE_CUTOFF:
            for(steps = encoderSteps(SID_BASE); steps > 0; steps--) (dir > 0 ? incFilterValue : decFilterValue)(&data[v].filter, SID_BASE);
            break;
        case LIVE_DELAY:
            turn_percent(&data[v].delay_send, dir * encoderSteps(SID_DELAY_SEND));
            break;
        default:
            turn_percent(&effectData.reverb.send[v], dir * encoderSteps(SID_REVERB_SEND));
            xQueueOverwrite(eff_queue, &effectData);
    }
    xQueueOverwrite(v ? v1_queue : v0_queue, (void*) &data[v]);
    live_cell(live.pos, false);
    if(menuPresetUnsaved() != live.star) live_preset_show(NULL);
}

// the bank's presets by name, on the one in use; NULL, or why there is none to choose
static const char *live_presets_read(void){
    namesFree(&live.names);
    live.at = 0;
    live.sure = false;
    cJSON *root = getBankRoot(current_bank);
    cJSON *bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
    for(int i = 0; i < cJSON_GetArraySize(bank); i++){
        const char *name = getPresetNameAtIndex(bank, &i);
        namesAdd(&live.names, name ? name : "");
        if(name && strcmp(name, current_preset_name) == 0) live.at = i;
    }
    const char *why = root == NULL ? "The bank cannot be read" : live.names.count == 0 ? "No presets in this bank" : NULL;
    cJSON_Delete(root);
    return why;
}

static void live_load(void){
    char ask_again[48];
    if(!live.sure && changes_to_lose()){
        live.sure = true;
        snprintf(ask_again, sizeof(ask_again), "Not saved! Press to load %s", live.names.items[live.at]);
        live_preset_show(ask_again);
        return;
    }
    live.sure = false;
    // (read again: only the names are kept while the page is open)
    cJSON *root = getBankRoot(current_bank);
    cJSON *preset = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "bank"), live.at);
    const bool there = preset != NULL, ok = there && load_preset(preset);
    cJSON_Delete(root);
    live_draw(!there ? "The bank cannot be read" : ok ? NULL : load_said);
}

int live_def_handler(int it_id, int event, void* event_data){
    switch(event){
        case EV_ENTERED_MENU:
            live.selected = live.sure = false;
            menuTFTLiveClear();
            live_draw(NULL);
            break;
        case EV_TIMER_REPEATING_FAST:
            live_meter(false);
            break;
        case EV_FWD:
        case EV_BWD: {
            const int dir = event == EV_FWD ? 1 : -1;
            if(!live.selected){
                const int was = live.pos;
                live.pos = (live.pos + dir + LIVE_ITEMS) % LIVE_ITEMS;
                live_item(was);
                live_item(live.pos);
            }else if(live.pos == 0){
                live.sure = false;
                live.at = (live.at + dir + live.names.count) % live.names.count;
                live_preset_show(NULL);
            }else live_turn(dir);
            break;
        }
        case EV_SHORT_PRESS:
            if(live.pos == 0){
                if(live.selected){
                    live_load();
                    break;
                }
                const char *why = live_presets_read();
                live.selected = why == NULL;
                live_preset_show(why);
                break;
            }
            live.selected = !live.selected;
            live_item(live.pos);
            break;
        case EV_LONG_PRESS:
            if(live.selected){       // one step back: release the value first
                live.selected = live.sure = false;
                live_item(live.pos);
                break;
            }
            namesFree(&live.names);
            TH_BROWSER("", 0, 0);
            menuTFTFlushMenuDataRect();
            return M_MAIN;
        default:
            break;
    }
    return 0;
}

int presets_menu_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PRESET_LOAD, M_PRESET_STORE, M_PRESET_NEW, M_PRESET_DELETE, M_PRESET_RESET};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0, list_pos = 0, selected = 0, submenu_active = 0;
    static cJSON *root = NULL, *bank = NULL;

    if(root == NULL && event != EV_TIMER_MENU_FB) list_pos = 0;
    bool confirmed = false;
    if(ask_open && event != EV_ENTERED_MENU && event != EV_TIMER_MENU_FB){
        const int yes = ask_event(event);
        if(yes < 0) return 0;
        if(root == NULL) load_preset_list(&root, &bank);    // Reset, pressed before the list was read
        else menuTFTPrintPresetList(bank, PRINT_CLEAR);
        if(!yes){
            if(selected) menuTFTSelectPreset(&list_pos, bank, selected);
            return 0;
        }
        confirmed = true;       // a short press: below, done
    }

    switch(event){
        case EV_ENTERED_MENU:
            ask_open = false;
            selected = 0;
            current_fb_pos = 0;
            menuTFTPrintMenuHSpaced(preset_choices, &n_preset_choices);
            menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, preset_choices, &n_preset_choices);
            print_current_preset();
            break;
        case EV_TIMER_COMPLETE:
            load_preset_list(&root, &bank);
            break;
        case EV_FWD:
            if(selected){
                //In list selection
                list_pos++;
                if(list_pos >= cJSON_GetArraySize(bank)) list_pos = 0;
                menuTFTSelectPreset(&list_pos, bank, selected);
            }else{
                //In topmenu selection
                menu_state_current++;
                if(menu_state_current >= states) menu_state_current = 0;
                menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, preset_choices, &n_preset_choices);
            }
            break;
        case EV_BWD:
            if(selected){
                //In list selection
                list_pos--;
                if(list_pos < 0) list_pos = bank ? cJSON_GetArraySize(bank) - 1 : 0;
                menuTFTSelectPreset(&list_pos, bank, selected);
            }else{
                //In topmenu selection
                menu_state_current--;
                if(menu_state_current < 0) menu_state_current = states - 1;
                menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, preset_choices, &n_preset_choices);
            }
            break;
        case EV_SHORT_PRESS:
            if(menu_states[menu_state_current] != M_PRESET_RESET){
                load_preset_list(&root, &bank);
                if(root == NULL) break;         // not readable: said on the screen
                // nothing to choose (New still works)
                if(menu_states[menu_state_current] != M_PRESET_NEW && cJSON_GetArraySize(bank) == 0){
                    ask_tell("No presets in this bank", "Save one with New");
                    break;
                }
            }
            switch(menu_states[menu_state_current]){
                case M_PRESET_NEW:
                    if(cJSON_GetArraySize(bank) >= MAX_PRESET_COUNT){   // before typing a name
                        ask_tell("The bank is full (30 presets)", "Delete one, or use another bank");
                        break;
                    }
                    //Selected new bank menu, prepare and return new menu state
                    menu_state_current = 0;
                    _state_json = (void*) root;
                    root = NULL;
                    bank = NULL;
                    return M_PRESET_NEW;
                    break;
                case M_PRESET_RESET:
                    if(!confirmed){
                        ask("Reset all settings", "", "reset them");
                        break;
                    }
                    current_fb_pos = menu_state_current;
                    //Reset current settings
                    initParams();
                    reset_hash = settings_hash();
                    print_current_preset();     // its * : no longer what the preset holds
                    //Display feedback
                    fb_state = MS_SUCCESS;
                    setTimerTopmenuFeedback(250, menu_ev_queue);
                    break;
                default:
                    //Menustate with "submenu"
                    if(!selected){
                        //Selecting top menu functionality
                        selected = 1;
                        if(!submenu_active)submenu_active = 1;
                        menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, preset_choices, &n_preset_choices);
                        //Print preset selection
                        menuTFTSelectPreset(&list_pos, bank, selected);
                    }else if(selected && submenu_active){   //in submenu
                        current_fb_pos = menu_state_current;
                        switch (menu_states[menu_state_current])
                        {
                            case M_PRESET_LOAD:
                                if(!confirmed && changes_to_lose()){
                                    ask("Not saved! Load", getPresetNameAtIndex(bank, &list_pos), "load it");
                                    break;
                                }
                                if(confirmed) menuTFTSelectPreset(&list_pos, bank, selected);
                                load_preset_page(cJSON_GetArrayItem(bank, list_pos));
                                break;
                            case M_PRESET_DELETE:
                                //Delete preset from bank
                                if(strcasecmp(current_preset_name, getPresetNameAtIndex(bank, &list_pos)) != 0){
                                    if(!confirmed){
                                        ask("Delete", getPresetNameAtIndex(bank, &list_pos), "delete it");
                                        break;
                                    }
                                    //Preset to delete is not current preset
                                    deletePreset(bank, &list_pos);
                                    if(!saveBank(root, current_bank, NO_ACTION)){
                                        cJSON_Delete(root);     // read again after the message: as it is on the card
                                        root = bank = NULL;
                                        fb_state = MS_ERROR;
                                        ask_tell("Not deleted", "The card cannot be written");
                                        setTimerTopmenuFeedback(250, menu_ev_queue);
                                        break;
                                    }
                                    fb_state = MS_SUCCESS;
                                    //Clearing list item
                                    if(list_pos != cJSON_GetArraySize(bank)){
                                        //deleted item not last in list, refresh
                                        menuTFTPrintPresetList(bank, PRINT_CLEAR);
                                    }else menuTFTClearListItem(&list_pos); //clear last item

                                    if(list_pos > 0) list_pos--;
                                    menuTFTSelectPreset(&list_pos, bank, selected);
                                }else{
                                    fb_state = MS_ERROR;
                                    ask_tell("This preset is in use", "Load another one first");
                                }
                                setTimerTopmenuFeedback(250, menu_ev_queue);
                                break;
                            case M_PRESET_STORE: ;
                                if(!confirmed){
                                    ask("Save over", getPresetNameAtIndex(bank, &list_pos), "save");
                                    break;
                                }
                                menuTFTSelectPreset(&list_pos, bank, selected);
                                //Save current settings to preset at index list_pos
                                cJSON* preset = buildPreset(getPresetNameAtIndex(bank, &list_pos));
                                cJSON_ReplaceItemInArray(bank, list_pos, preset);
                                //Save bank file
                                fb_state = saveBank(root, current_bank, NO_ACTION) ? MS_SUCCESS : MS_ERROR;
                                if(fb_state == MS_SUCCESS){     // the one in use now, as after New
                                    snprintf(current_preset_name, sizeof(current_preset_name), "%s", getPresetNameAtIndex(bank, &list_pos));
                                    savePresetConfig(current_preset_name, current_bank);
                                    settings_saved();
                                    print_current_preset();
                                }else{
                                    cJSON_Delete(root);     // (as above: or the next save would write this one too)
                                    root = bank = NULL;
                                    ask_tell("Not saved", "The card cannot be written");
                                }
                                setTimerTopmenuFeedback(250, menu_ev_queue);
                                break;
                            default:
                                break;
                            }
                    }
                    break;
                }
            break;
        case EV_LONG_PRESS:
            if(!selected){
                //exiting menu
                menu_state_current = 0;
                list_pos = 0;
                cJSON_Delete(root);
                _state_json = NULL;
                root = NULL;
                bank = NULL;
                menuTFTFlushMenuDataRect();
                return M_PRESET;
            }else{
                //Deselect
                selected = 0;
                list_pos = 0;
                if(submenu_active) submenu_active = 0;
                menuTFTSelectPreset(&list_pos, bank, selected);
                menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, preset_choices, &n_preset_choices);
            }
            break;
        case EV_TIMER_MENU_FB:
            //Display feedback when timer triggered
            if(event_data != NULL)menuTFTFeedbackMenuItemHSpaced((int*) event_data, &current_fb_pos, preset_choices, &n_preset_choices, fb_state);
            else ESP_LOGE("UI", "Error displaying feedback");
            break;
        default:
            break;
    }
    
    return 0; // remain in current menu  
}

// Preset > Banks: frames a bank in the list (and tells the test harness which)
static void bank_select(int *pos, list_t *files, int selected){
    menuTFTSelectPresetBank(pos, files, selected);
    if(selected && files != NULL && *pos >= 0 && *pos < files->count)
        TH_BROWSER((char *)list_get_item(files, *pos)->value, *pos, files->count);
}

int banks_menu_def_handler(int it_id, int event, void* event_data){
    const int menu_states[] = {M_PRESET_BANK_LOAD, M_PRESET_BANK_NEW, M_PRESET_BANK_DELETE};
    const int states = sizeof(menu_states)/sizeof(int);
    static int menu_state_current = 0, list_pos = 0, selected = 0, submenu_active = 0;
    static list_t* file_list = NULL;

    bool confirmed = false;
    if(ask_open && event != EV_ENTERED_MENU && event != EV_TIMER_MENU_FB){
        const int yes = ask_event(event);
        if(yes < 0) return 0;
        menuTFTPrintBankList(file_list, PRINT_CLEAR);
        if(!yes){
            bank_select(&list_pos, file_list, selected);
            return 0;
        }
        confirmed = true;       // a short press: below, done
    }

    switch(event){
        case EV_ENTERED_MENU:
            ask_open = false;
            selected = 0;
            current_fb_pos = 0;
            menuTFTPrintMenuHSpaced(bank_choices, &n_bank_choices);
            menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, bank_choices, &n_bank_choices);
            menuTFTPrintCurrentPresetSettings("Current bank: ", current_bank);
            break;
        case EV_TIMER_COMPLETE:
            load_bank_list(&file_list);
            break;
        case EV_FWD:
            if(selected){
                //In list selection
                list_pos++;
                if(list_pos >= file_list->count) list_pos = 0;
                bank_select(&list_pos, file_list, selected);
                break;
            }
            //In topmenu selection
            menu_state_current++;
            if(menu_state_current >= states) menu_state_current = 0;
            menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, bank_choices, &n_bank_choices);
            break;
        case EV_BWD:
            if(selected){
                //In list selection
                list_pos--;
                if(list_pos < 0) list_pos = file_list->count - 1;
                bank_select(&list_pos, file_list, selected);
                break;
            }
            //In topmenu selection
            menu_state_current--;
            if(menu_state_current < 0) menu_state_current = states - 1;
            menuTFTSelectMenuItemHSpaced(&menu_state_current, 0, bank_choices, &n_bank_choices);
            break;
        case EV_SHORT_PRESS:
            load_bank_list(&file_list);
            if(menu_states[menu_state_current] != M_PRESET_BANK_NEW && file_list->count == 0){    // none to choose
                ask_tell("No banks on the card", "Make one with New");
                break;
            }
            if(menu_states[menu_state_current] == M_PRESET_BANK_NEW){
                //Selected new bank menu, prepare and return new menu state
                _state_data = (void*) file_list;
                menu_state_current = 0;
                list_pos = 0;   
                file_list = NULL;
                return M_PRESET_BANK_NEW;
            }else if(!selected){
                //Selecting top menu functionality
                selected = 1;
                if(!submenu_active) submenu_active = 1;
                menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, bank_choices, &n_bank_choices);
                //Print bank selection
                bank_select(&list_pos, file_list, selected);
            }else if(selected && submenu_active){   //in submenu
                current_fb_pos = menu_state_current;
                if(list_get_item(file_list, list_pos) == NULL) break;       // no banks: the card cannot be read
                switch (menu_states[menu_state_current]){
                    case M_PRESET_BANK_LOAD:
                        //Loading bank and preset at index 0 (the bank in use changes only if it has one)
                        char *bname = (char*)list_get_item(file_list, list_pos)->value;
                        cJSON* root = getBankRoot(bname);
                        cJSON* bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
                        cJSON* preset = cJSON_GetArrayItem(bank, 0);
                        if(preset == NULL){
                            cJSON_Delete(root);
                            fb_state = MS_ERROR;
                            if(root == NULL) ask_tell("The bank cannot be read", "Its file on the card is damaged");
                            else ask_tell("The bank has no presets", "Load it after saving one into it");
                            setTimerTopmenuFeedback(250, menu_ev_queue);
                            break;
                        }
                        if(!confirmed && changes_to_lose()){
                            cJSON_Delete(root);
                            ask("Not saved! Load bank", bname, "load it");
                            break;
                        }
                        snprintf(current_bank, sizeof(current_bank), "%s", bname);
                        if(confirmed) bank_select(&list_pos, file_list, selected);
                        menuTFTPrintCurrentPresetSettings("Current bank: ", current_bank);
                        // (in CONFIG at once: it was only on leaving Preset with a long press; left
                        // otherwise, a restart came back on the old bank, or one since deleted)
                        load_preset_page(preset);
                        cJSON_Delete(root);
                        break;
                    case M_PRESET_BANK_DELETE: ;
                        //Delete preset from bank
                        char* bn;
                        bn = (char*)list_get_item(file_list, list_pos)->value;
                        if(strcmp(bn, current_bank) != 0){
                            //currentbank != bank to delete
                            if(!confirmed){
                                ask("Delete bank", bn, "with its presets");
                                break;
                            }
                            if(!deleteBank(bn)){
                                fb_state = MS_ERROR;
                                ask_tell("Not deleted", "The card cannot be written");
                                setTimerTopmenuFeedback(250, menu_ev_queue);
                                break;
                            }
                            fb_state = MS_SUCCESS;
                            //free old list
                            list_free(file_list);
                            //create updated list
                            file_list = read_banks();
                            //clear deleted bank from list
                            if(file_list != NULL && list_pos != file_list->count){
                                //deleted item not last in list, refresh
                                menuTFTPrintBankList(file_list, PRINT_CLEAR);
                            }else menuTFTClearListItem(&list_pos); //clear last item
                                 
                            if(list_pos > 0) list_pos--;
                            bank_select(&list_pos, file_list, selected);
                        }else{
                            //currentbank == bank to delete, issue error
                            fb_state = MS_ERROR;
                            ask_tell("This bank is in use", "Load another one first");
                        }
                        setTimerTopmenuFeedback(250, menu_ev_queue); 
                        break;
                    default:
                        break;
                }
            }
            break;
        case EV_LONG_PRESS:
            if(!selected){
                menu_state_current = 0;
                list_pos = 0;
                if(file_list != NULL)list_free(file_list);
                file_list = NULL;
                _state_data = NULL;
                menuTFTFlushMenuDataRect();
                return M_PRESET;
            }else{
                //Deselect
                selected = 0;
                list_pos = 0;
                if(submenu_active) submenu_active = 0;
                bank_select(&list_pos, file_list, selected);
                menuTFTSelectMenuItemHSpaced(&menu_state_current, selected, bank_choices, &n_bank_choices);
            }
            break;
        case EV_TIMER_MENU_FB:
            //Display feedback when timer is triggered
            if(event_data != NULL)menuTFTFeedbackMenuItemHSpaced((int*) event_data, &current_fb_pos, bank_choices, &n_bank_choices, fb_state);
            else ESP_LOGE("UI", "Error displaying feedback");
        default:
            break;
    }
    
    return 0; // remain in current menu  
}

int preset_new_def_handler(int it_id, int event, void* event_data){
    static char name[PRESET_NAME_SZ + 1];
    char *buf;
    static cJSON *root, *bank, *preset;
    switch(event){
        case EV_ENTERED_MENU:
            bzero(name, sizeof(name));
            root = bank = NULL;
            if(_state_json != NULL){
                root = (cJSON*) _state_json;
                bank = cJSON_GetObjectItemCaseSensitive(root, "bank");
            }else ESP_LOGE("PRESET", "_state_json is NULL");
            te_begin("Enter preset name:", "abcdefghijklmnopqrstuvwxyz0123456789", name, 12);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    cJSON_Delete(root);
                    root = _state_json = NULL;
                    bank = NULL;
                    return M_PRESET_P;
                case TE_SAVE:
                    if(name[0] == 0){
                        te_message("Empty: type a name, or Cancel", 1);
                        break;
                    }
                    //Check if input is valid -> preset with same name already exists
                    if(bank != NULL && cJSON_GetArraySize(bank) < MAX_PRESET_COUNT){
                        buf = strdup(name);
                        if(buf == NULL) break;
                        if(validatePresetNameInput(buf, bank)){
                            //Input valid, build preset, then save to bank
                            preset = buildPreset(buf);
                            addPreset(bank, preset);
                            if(!saveBank(root, current_bank, NO_ACTION)){
                                cJSON_DeleteItemFromArray(bank, cJSON_GetArraySize(bank) - 1);
                                te_message("The card cannot be written", 1);
                                free(buf);
                                break;
                            }
                            cJSON_Delete(root);
                            snprintf(current_preset_name, sizeof(current_preset_name), "%.*s", PRESET_NAME_SZ - 1, name);
                            savePresetConfig(current_preset_name, current_bank);
                            settings_saved();
                            free(buf);
                            root = _state_json = NULL;
                            bank = NULL;
                            return M_PRESET_P;
                        }
                        free(buf);
                        te_message("That name is in use", 1);
                    }else{
                        te_message(bank != NULL ? "The bank is full (30 presets)" : "The bank cannot be read", 1);
                    }
                    break;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            cJSON_Delete(root);
            root = _state_json = NULL;
            bank = NULL;
            return M_PRESET_P;
        default:
            break;
    }

    return 0; // remain in current menu
}

int preset_bank_new_def_handler(int it_id, int event, void* event_data){
    static char name[9];
    char nbuf[64];
    static list_t* file_list;
    switch(event){
        case EV_ENTERED_MENU:
            bzero(name, sizeof(name));
            file_list = (list_t*) _state_data;
            te_begin("Enter bank name:", "abcdefghijklmnopqrstuvwxyz0123456789", name, 8);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
            switch(te_event(event)){
                case TE_CANCEL:
                    list_free(file_list);
                    file_list = _state_data = NULL;
                    return M_PRESET_B;
                case TE_SAVE:
                    if(name[0] == 0){
                        te_message("Empty: type a name, or Cancel", 1);
                        break;
                    }
                    snprintf(nbuf, sizeof(nbuf), "/sdcard/banks/%s.JSN", name);
                    if(file_list == NULL) break;
                    if(file_list->count >= MAX_BANK_COUNT){
                        te_message("No room for more banks", 1);
                    }else if(fileExists(nbuf) != 0){
                        te_message("A bank has that name", 1);
                    }else{
                        if(!initBank(nbuf)){
                            te_message("The card cannot be written", 1);
                            break;
                        }
                        menuTFTFlushMenuDataRect();
                        list_free(file_list);
                        file_list = _state_data = NULL;
                        return M_PRESET_B;
                    }
                    break;
                default:
                    break;
            }
            break;
        case EV_LONG_PRESS:
            list_free(file_list);
            file_list = _state_data = NULL;
            return M_PRESET_B;
    }

    return 0; // remain in current menu
}
