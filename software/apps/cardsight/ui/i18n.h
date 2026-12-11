// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file i18n.h
 * @brief Interface language of the on-screen UI.
 *
 * The UI carries both Chinese and English strings. A build can choose which
 * one it starts with, and the settings sheet switches between them at runtime
 * without rebuilding the firmware.
 */
#ifndef CARDSIGHT_UI_I18N_H
#define CARDSIGHT_UI_I18N_H

#include <stdbool.h>

/** @brief Languages the UI ships with. */
enum cardsight_lang {
	CARDSIGHT_LANG_ZH, /**< Simplified Chinese. */
	CARDSIGHT_LANG_EN, /**< English. */
};

/**
 * @brief Return the active interface language.
 *
 * @return The language currently shown by the UI.
 */
enum cardsight_lang cardsight_lang(void);
/**
 * @brief Select the interface language.
 *
 * @details Takes effect on the next widget rebuild; the caller schedules it.
 *
 * @param[in] lang Language to show.
 */
void cardsight_set_lang(enum cardsight_lang lang);
/**
 * @brief Return whether the active language is Chinese.
 *
 * @return True when Chinese is active.
 */
bool cardsight_lang_zh(void);
/**
 * @brief Pick the string for the active language.
 *
 * @param[in] en English text.
 * @param[in] zh Chinese text.
 * @return The active language's text.
 */
const char *cardsight_text(const char *en, const char *zh);

/**
 * @brief Select one of the two translations of a user-facing string.
 *
 * @param[in] en English text.
 * @param[in] zh Chinese text.
 */
#define T(en, zh) cardsight_text((en), (zh))

#endif
