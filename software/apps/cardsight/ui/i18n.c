// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file i18n.c
 * @brief Interface language of the on-screen UI.
 *
 * The board build starts in Chinese; the host and WebAssembly builds start in
 * English so the documentation simulator keeps its English default. The
 * settings sheet switches either build at runtime.
 */
#include "ui/i18n.h"

#ifndef CARDSIGHT_UI_LANG_ZH
#define CARDSIGHT_UI_LANG_ZH 0
#endif

/** @brief Active interface language; only the LVGL task changes it. */
static enum cardsight_lang active_lang = CARDSIGHT_UI_LANG_ZH ? CARDSIGHT_LANG_ZH : CARDSIGHT_LANG_EN;

/**
 * @brief Return the active interface language.
 *
 * @return The language currently shown by the UI.
 */
enum cardsight_lang cardsight_lang(void)
{
	return active_lang;
}

/**
 * @brief Select the interface language.
 *
 * @details Takes effect on the next widget rebuild; the caller schedules it.
 *
 * @param[in] lang Language to show.
 */
void cardsight_set_lang(enum cardsight_lang lang)
{
	active_lang = lang == CARDSIGHT_LANG_EN ? CARDSIGHT_LANG_EN : CARDSIGHT_LANG_ZH;
}

/**
 * @brief Return whether the active language is Chinese.
 *
 * @return True when Chinese is active.
 */
bool cardsight_lang_zh(void)
{
	return active_lang == CARDSIGHT_LANG_ZH;
}

/**
 * @brief Pick the string for the active language.
 *
 * @param[in] en English text.
 * @param[in] zh Chinese text.
 * @return The active language's text.
 */
const char *cardsight_text(const char *en, const char *zh)
{
	return cardsight_lang_zh() ? zh : en;
}
