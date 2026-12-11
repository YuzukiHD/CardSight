// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file ui_sim.c
 * @brief PC renderer for the CardSight UI.
 *
 * The real LVGL, pages, and glass material are built against small host stubs,
 * rendered to an in-memory RGB888 frame, and written as PPM files for visual
 * inspection. The fixture fills a model with a 32 GB card holding three
 * partitions and a representative directory listing.
 */

#include "ui/ui_private.h"

#include <bits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** @brief Simulated panel width in pixels. */
#define SIM_WIDTH  240
/** @brief Simulated panel height in pixels. */
#define SIM_HEIGHT 284

/** @brief Model snapshot returned to the UI by cardsight_snapshot(). */
static struct cardsight_state model;
/** @brief Render target: a full RGB888 frame, aligned for the draw code. */
static uint8_t framebuffer[SIM_WIDTH * SIM_HEIGHT * 3U] __attribute__((aligned(64)));
/** @brief Simulated LVGL tick in milliseconds, advanced by the test. */
static uint32_t tick_ms;

/**
 * @brief LVGL tick callback backed by the simulated clock.
 *
 * @return Current simulated time in milliseconds.
 */
static uint32_t sim_tick(void)
{
	return tick_ms;
}

/**
 * @brief Host implementation of the kernel logger; writes to stderr.
 *
 * @param[in] level  Log level; ignored.
 * @param[in] module Module name; ignored.
 * @param[in] format printf-style message format.
 * @param[in] ...    Arguments for @p format.
 */
void log_print(int level, const char *module, const char *format, ...)
{
	va_list arguments;

	(void)level;
	(void)module;
	va_start(arguments, format);
	vfprintf(stderr, format, arguments);
	va_end(arguments);
}

/**
 * @brief Host implementation of the application snapshot.
 *
 * @details Copies the fixture model so the UI sees a stable card state.
 *
 * @param[out] state Snapshot destination.
 */
void cardsight_snapshot(struct cardsight_state *state)
{
	*state = model;
}

/**
 * @brief Host stub for the application request queue.
 *
 * @param[in] request Request that would be sent; ignored.
 */
void send_request(const struct cardsight_request *request)
{
	(void)request;
}

/**
 * @brief Host stub reporting the simulated panel geometry.
 *
 * @details Fills the info with SIM_WIDTH x SIM_HEIGHT, a 16-bit swapped
 *          framebuffer stride, and success.
 *
 * @param[out] info Display information to fill.
 * @return 0.
 */
int sunxi_display_get_info(struct sunxi_display_info *info)
{
	memset(info, 0, sizeof(*info));
	info->width = SIM_WIDTH;
	info->height = SIM_HEIGHT;
	info->fb_width = SIM_WIDTH;
	info->fb_height = SIM_HEIGHT;
	info->stride = SIM_WIDTH * 2U;
	info->bytes_per_pixel = 2U;
	info->pixels_swapped = true;
	return 0;
}

/**
 * @brief LVGL flush callback; the full frame is already in @c framebuffer.
 *
 * @details Does not copy anything and immediately marks the display ready.
 *
 * @param[in] display Display being flushed.
 * @param[in] area    Changed area; ignored.
 * @param[in] pixels  Source pixels; ignored.
 */
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
	(void)area;
	(void)pixels;
	lv_display_flush_ready(display);
}

/**
 * @brief Fill the model with a representative 32 GB card.
 *
 * @details Sets a 32 GB card with a valid identity, three 20-million-sector
 *          partitions formatted as FAT32, exFAT, and ext4 (the third read-only),
 *          and a file listing that includes a very long UTF-8 name, several
 *          directories, and a mix of file sizes.
 */
static void fixture(void)
{
	/* one filesystem per fixture partition */
	static const char *const types[] = { "FAT32", "exFAT", "ext4" };
	/* partition labels shown in the fixture */
	static const char *const labels[] = { "BOOT", "PHOTOS", "LINUX" };
	/* the directory listing: long UTF-8, directories, and varied sizes */
	static const struct {
		/** @brief Entry name, including one very long UTF-8 name. */
		const char *name;
		/** @brief Entry size in bytes. */
		uint64_t size;
		/** @brief True for directory entries. */
		bool dir;
	} files[] = {
		{ "A-very-long-file-name-used-to-check-ellipsis.txt", 88123U, false },
		{ "DCIM", 0U, true },
		{ "Music", 0U, true },
		{ "System Volume Information", 0U, true },
		{ "hello.txt", 11U, false },
		{ "IMG_20261106_123456.jpg", 4200000U, false },
		{ "README.md", 1234U, false },
	};

	memset(&model, 0, sizeof(model));
	model.card_present = true;
	model.card_writable = true;
	model.card_info_valid = true;
	model.sectors = 62333952U;
	model.partition_count = 3U;
	model.table = BLK_PARTITION_TABLE_MBR;
	snprintf(model.card.identity.product_name, sizeof(model.card.identity.product_name), "SK32G");
	model.card.mode = "SDR104";
	model.card.clock = 200000000U;
	model.card.bus_width = 4U;
	model.card.tuned = true;
	model.card.high_capacity = true;
	for (uint32_t index = 0U; index < model.partition_count; index++) {
		struct storage_proxy_partition_info *part = &model.partitions[index];

		part->partno = index + 1U;
		part->sectors = 20000000U;
		part->present = true;
		part->selected = true;
		part->writable = index != 2U;
		part->status = 0;
		snprintf(part->device, sizeof(part->device), "mmcblk0p%u", index + 1U);
		snprintf(part->volume.fstype, sizeof(part->volume.fstype), "%s", types[index]);
		snprintf(part->volume.label, sizeof(part->volume.label), "%s", labels[index]);
		part->volume.free_bytes = 12000000000ULL;
	}
	model.files.valid = true;
	model.files.partition = 2U;
	snprintf(model.files.path, sizeof(model.files.path), "/");
	model.files.count = ARRAY_SIZE(files);
	model.files.total = ARRAY_SIZE(files);
	for (uint32_t index = 0U; index < ARRAY_SIZE(files); index++) {
		snprintf(model.files.entries[index].name, sizeof(model.files.entries[index].name), "%s",
			files[index].name);
		model.files.entries[index].size = files[index].size;
		model.files.entries[index].dir = files[index].dir;
	}
}

/**
 * @brief Write the framebuffer as a binary PPM file.
 *
 * @details Emits a P6 header and copies each pixel in RGB order, swapping the
 *          LVGL BGR byte order. Per-row conversion goes through a small static
 *          row buffer. Errors are reported with perror and do not abort.
 *
 * @param[in] path Output file path.
 */
static void save_ppm(const char *path)
{
	/** @brief Reused scanline buffer for the RGB-to-PPM channel swap. */
	static uint8_t row[SIM_WIDTH * 3U];
	FILE *file = fopen(path, "wb");

	if (file == NULL) {
		perror(path);
		return;
	}
	fprintf(file, "P6\n%d %d\n255\n", SIM_WIDTH, SIM_HEIGHT);
	for (uint32_t y = 0U; y < SIM_HEIGHT; y++) {
		const uint8_t *source = framebuffer + (size_t)y * SIM_WIDTH * 3U;

		for (uint32_t x = 0U; x < SIM_WIDTH; x++) {
			row[x * 3U] = source[x * 3U + 2U];
			row[x * 3U + 1U] = source[x * 3U + 1U];
			row[x * 3U + 2U] = source[x * 3U];
		}
		fwrite(row, sizeof(row), 1U, file);
	}
	fclose(file);
	printf("wrote %s\n", path);
}

/**
 * @brief Find a label with an exact text below an object.
 *
 * @details Walks the object tree depth first, which lets the language check
 *          look for the language button's text inside the settings sheet.
 *
 * @param[in] object Root of the subtree to search.
 * @param[in] text   Exact label text to find.
 * @return The label, or NULL when no label carries the text.
 */
static lv_obj_t *find_label_text(lv_obj_t *object, const char *text)
{
	for (uint32_t index = 0U; index < lv_obj_get_child_count(object); index++) {
		lv_obj_t *child = lv_obj_get_child(object, (int32_t)index);
		lv_obj_t *found;

		if (lv_obj_check_type(child, &lv_label_class) &&
		    strcmp(lv_label_get_text(child), text) == 0) {
			return child;
		}
		found = find_label_text(child, text);
		if (found != NULL) {
			return found;
		}
	}
	return NULL;
}

/**
 * @brief Check that a font carries every UTF-8 character of a string.
 *
 * @details Decodes UTF-8 by hand so the check does not depend on LVGL's
 *          internal text helpers. A missing glyph renders as a box, which is
 *          exactly what the language self-test must catch.
 *
 * @param[in] font Font to inspect.
 * @param[in] text String in UTF-8.
 * @return True when every character has a glyph.
 */
static bool font_covers(const lv_font_t *font, const char *text)
{
	const uint8_t *cursor = (const uint8_t *)text;

	while (*cursor != 0U) {
		uint32_t codepoint;
		uint32_t length;
		lv_font_glyph_dsc_t description;

		if (*cursor < 0x80U) {
			codepoint = *cursor;
			length = 1U;
		} else if ((*cursor & 0xe0U) == 0xc0U) {
			codepoint = *cursor & 0x1fU;
			length = 2U;
		} else if ((*cursor & 0xf0U) == 0xe0U) {
			codepoint = *cursor & 0x0fU;
			length = 3U;
		} else {
			codepoint = *cursor & 0x07U;
			length = 4U;
		}
		for (uint32_t index = 1U; index < length; index++) {
			codepoint = (codepoint << 6) | (cursor[index] & 0x3fU);
		}
		if (!lv_font_get_glyph_dsc(font, &description, codepoint, 0U)) {
			return false;
		}
		cursor += length;
	}
	return true;
}

/**
 * @brief Render every page and interaction scene to /tmp as PPM files.
 *
 * @details Initialises LVGL in full-render mode onto the static framebuffer,
 *          builds the fixture, and renders each page. It then exercises the
 *          error sheet, the detecting overlay, Files navigation, a pressed
 *          button, the layout editor, a scrolled Info page, and the proxy row
 *          selection with its disabled state.
 *
 * @return 0.
 */
int main(void)
{
	/* pages and interaction states to render */
	static const struct {
		/** @brief Scene name used in the output file name. */
		const char *name;
		/** @brief Page to show. */
		enum cardsight_mode mode;
		/** @brief True to render the Files page in directory view. */
		bool files_detail;
	} scenes[] = {
		{ "direct", CARDSIGHT_DIRECT, false },
		{ "proxy", CARDSIGHT_PROXY, false },
		{ "manage", CARDSIGHT_MANAGE, false },
		{ "files", CARDSIGHT_FILES, false },
		{ "files-list", CARDSIGHT_FILES, true },
		{ "info", CARDSIGHT_INFO, false },
	};
	lv_display_t *display;

	lv_init();
	lv_tick_set_cb(sim_tick);
	display = lv_display_create(SIM_WIDTH, SIM_HEIGHT);
	lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB888);
	lv_display_set_buffers(display, framebuffer, NULL, sizeof(framebuffer),
		LV_DISPLAY_RENDER_MODE_FULL);
	lv_display_set_flush_cb(display, flush);
	fixture();


	for (uint32_t index = 0U; index < ARRAY_SIZE(scenes); index++) {
		char path[64];

		ui.files_detail = scenes[index].files_detail;
		if (scenes[index].files_detail) {
			ui.files_partition = 2U;
			snprintf(ui.files_path, sizeof(ui.files_path), "/");
		}
		cardsight_ui_refresh(NULL);
		show_page(scenes[index].mode);
		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(display);
		snprintf(path, sizeof(path), "/tmp/ui-%s.ppm", scenes[index].name);
		save_ppm(path);

	}
	/* a failed card read opens the error sheet */
	{
		model.error = -EIO;
		model.request = CARDSIGHT_REQUEST_SCAN;
		snprintf(model.operation, sizeof(model.operation), "%s", "Card read/write error");
		snprintf(model.card_error, sizeof(model.card_error), "%s", "CMD5 Read Timeout");
		ui.dismissed_error = 0;
		cardsight_ui_refresh(NULL);
		for (uint32_t step = 0U; step < 5U; step++) {
			tick_ms += 10U;
			lv_timer_handler();
		}
		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(display);
		save_ppm("/tmp/ui-error.ppm");
		model.error = 0;
		model.card_error[0] = '\0';
		model.request = CARDSIGHT_REQUEST_SCAN;
	}
	/* a card is being identified */
	{
		model.card_detecting = true;
		model.card_present = false;
		cardsight_ui_refresh(NULL);
		for (uint32_t step = 0U; step < 5U; step++) {
			tick_ms += 10U;
			lv_timer_handler();
		}
		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(display);
		save_ppm("/tmp/ui-detecting.ppm");
		model.card_detecting = false;
	}
	/* files: enter a directory, then come straight back */
	{
		ui.files_detail = true;
		ui.files_partition = 2U;
		snprintf(ui.files_path, sizeof(ui.files_path), "/");
		cardsight_ui_refresh(NULL);
		show_page(CARDSIGHT_FILES);
		lv_refr_now(display);
		files_go_back();
		cardsight_ui_refresh(NULL);
		show_page(CARDSIGHT_FILES);
		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(display);
		save_ppm("/tmp/ui-files-back.ppm");
	}
	/* pressed / checked states, to prove the theme cannot draw a box */
	{
		lv_obj_t *button = NULL;

		cardsight_ui_refresh(NULL);
		show_page(CARDSIGHT_DIRECT);
		for (uint32_t child = 0U; child < lv_obj_get_child_count(ui.tiles[CARDSIGHT_DIRECT]); child++) {
			lv_obj_t *item = lv_obj_get_child(ui.tiles[CARDSIGHT_DIRECT], (int32_t)child);

			if (lv_obj_check_type(item, &lv_button_class)) {
				button = item;
				break;
			}
		}
		if (button != NULL) {
			lv_obj_add_state(button, LV_STATE_PRESSED);
			printf("pressed bg_opa=%d bg_color=%06lx opa=%d image=%p\n",
				(int)lv_obj_get_style_bg_opa(button, 0),
				(unsigned long)lv_color_to_u32(lv_obj_get_style_bg_color(button, 0)) & 0xffffffUL,
				(int)lv_obj_get_style_opa(button, 0),
				(void *)lv_obj_get_style_bg_image_src(button, 0));
			printf("pressed state=%lx outline=%d border=%d side=%d shadow=%d radius=%d\n",
				(unsigned long)lv_obj_get_state(button),
				(int)lv_obj_get_style_outline_width(button, 0),
				(int)lv_obj_get_style_border_width(button, 0),
				(int)lv_obj_get_style_border_side(button, 0),
				(int)lv_obj_get_style_shadow_width(button, 0),
				(int)lv_obj_get_style_radius(button, 0));
		}
		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(display);
		save_ppm("/tmp/ui-pressed.ppm");
	}

	/* the partition layout editor */
	ui.mode = CARDSIGHT_MANAGE;
	ui.layout_editor = true;
	ui.layout_table = BLK_PARTITION_TABLE_MBR;
	ui.layout_content[0] = BLK_PARTITION_EXFAT;
	cardsight_ui_refresh(NULL);
	lv_obj_invalidate(lv_screen_active());
	lv_refr_now(display);
	save_ppm("/tmp/ui-layout.ppm");
	ui.layout_editor = false;

	/* show the info page scrolled, to check that rows stop below the header */
	ui.files_detail = false;
	cardsight_ui_refresh(NULL);
	show_page(CARDSIGHT_INFO);
	{
		lv_obj_t *tile = ui.tiles[CARDSIGHT_INFO];

		for (uint32_t child = 0U; child < lv_obj_get_child_count(tile); child++) {
			lv_obj_t *item = lv_obj_get_child(tile, (int32_t)child);

			if (lv_obj_is_scrollable(item)) {
				lv_obj_scroll_to_y(item, 90, LV_ANIM_OFF);
				break;
			}
		}
	}
	lv_obj_invalidate(lv_screen_active());
	lv_refr_now(display);
	save_ppm("/tmp/ui-info-scroll.ppm");

	/* proxy partition selection: the same row clicked three times, rendered after each */
	{
		lv_obj_t *row = NULL;

		ui.files_detail = false;
		cardsight_ui_refresh(NULL);
		show_page(CARDSIGHT_PROXY);
		for (uint32_t child = 0U; child < lv_obj_get_child_count(ui.tiles[CARDSIGHT_PROXY]); child++) {
			lv_obj_t *item = lv_obj_get_child(ui.tiles[CARDSIGHT_PROXY], (int32_t)child);

			if (!lv_obj_is_scrollable(item)) {
				continue;
			}
			for (uint32_t index = 0U; index < lv_obj_get_child_count(item); index++) {
				lv_obj_t *entry = lv_obj_get_child(item, (int32_t)index);

				if (lv_obj_is_clickable(entry)) {
					row = entry;
					break;
				}
			}
			if (row != NULL) {
				break;
			}
		}
		if (row != NULL) {
			lv_obj_invalidate(lv_screen_active());
			lv_refr_now(display);
			save_ppm("/tmp/ui-proxy-sel0.ppm");
			printf("proxy sel0: checked=%d border=%d bg=%d selected=%08lx\n",
				(int)lv_obj_has_state(row, LV_STATE_CHECKED),
				(int)lv_obj_get_style_border_width(row, LV_PART_MAIN),
				(int)lv_obj_get_style_bg_opa(row, LV_PART_MAIN), (unsigned long)ui.selected);
			for (uint32_t step = 1U; step <= 3U; step++) {
				char path[64];

				lv_obj_send_event(row, LV_EVENT_CLICKED, NULL);
				lv_obj_invalidate(lv_screen_active());
				lv_refr_now(display);
				snprintf(path, sizeof(path), "/tmp/ui-proxy-sel%u.ppm", (uint32_t)step);
				save_ppm(path);
				printf("proxy sel%u: checked=%d border=%d bg=%d selected=%08lx\n",
					(uint32_t)step, (int)lv_obj_has_state(row, LV_STATE_CHECKED),
					(int)lv_obj_get_style_border_width(row, LV_PART_MAIN),
					(int)lv_obj_get_style_bg_opa(row, LV_PART_MAIN),
					(unsigned long)ui.selected);
			}
			/* what the board may be doing: a busy model disables the rows */
			lv_obj_send_event(row, LV_EVENT_CLICKED, NULL);
			set_disabled(row, true);
			lv_obj_invalidate(lv_screen_active());
			lv_refr_now(display);
			save_ppm("/tmp/ui-proxy-disabled.ppm");
			printf("proxy disabled: border=%d side=%d bg=%d opa=%d\n",
				(int)lv_obj_get_style_border_width(row, LV_PART_MAIN),
				(int)lv_obj_get_style_border_side(row, LV_PART_MAIN),
				(int)lv_obj_get_style_bg_opa(row, LV_PART_MAIN),
				(int)lv_obj_get_style_opa(row, LV_PART_MAIN));
		}
	}
	/* Bilingual self-test: both page sets, the settings sheet, and the language switch. */
	{
		static const struct {
			const char *tag;
			enum cardsight_lang lang;
			const char *title;
			const char *button;
		} passes[] = {
			{ "en", CARDSIGHT_LANG_EN, "Direct", "Language: English" },
			{ "zh", CARDSIGHT_LANG_ZH, "直连", "语言：中文" },
		};
		static const struct {
			const char *name;
			enum cardsight_mode mode;
		} pages[] = {
			{ "direct", CARDSIGHT_DIRECT },
			{ "proxy", CARDSIGHT_PROXY },
			{ "manage", CARDSIGHT_MANAGE },
			{ "files", CARDSIGHT_FILES },
			{ "info", CARDSIGHT_INFO },
		};
		int failures = 0;

		/* the detecting scene left the fixture without a card; restore the full card */
		fixture();
		for (uint32_t pass = 0U; pass < ARRAY_SIZE(passes); pass++) {
			cardsight_set_lang(passes[pass].lang);
			ui.files_detail = false;
			ui.manage_detail = false;
			ui.layout_editor = false;
			cardsight_ui_refresh(NULL);
			show_page(CARDSIGHT_DIRECT);
			printf("language %s: title=\"%s\" %s\n", passes[pass].tag,
				lv_label_get_text(ui.header_title),
				strcmp(lv_label_get_text(ui.header_title), passes[pass].title) == 0 ?
					"OK" : "FAIL");
			if (strcmp(lv_label_get_text(ui.header_title), passes[pass].title) != 0) {
				failures++;
			}
			for (uint32_t page = 0U; page < ARRAY_SIZE(pages); page++) {
				char path[64];

				show_page(pages[page].mode);
				lv_obj_invalidate(lv_screen_active());
				lv_refr_now(display);
				snprintf(path, sizeof(path), "/tmp/ui-%s-%s.ppm", pages[page].name,
					passes[pass].tag);
				save_ppm(path);
			}
			show_page(CARDSIGHT_DIRECT);
			settings_open_async(NULL);
			lv_obj_invalidate(lv_screen_active());
			lv_refr_now(display);
			{
				char path[64];

				snprintf(path, sizeof(path), "/tmp/ui-settings-%s.ppm", passes[pass].tag);
				save_ppm(path);
			}
			printf("language %s: settings button \"%s\" %s\n", passes[pass].tag,
				passes[pass].button,
				find_label_text(ui.settings_dialog, passes[pass].button) != NULL ?
					"OK" : "FAIL");
			if (find_label_text(ui.settings_dialog, passes[pass].button) == NULL) {
				failures++;
			}
			settings_close_event(NULL);
			for (uint32_t step = 0U; step < 5U; step++) {
				tick_ms += 10U;
				lv_timer_handler();
			}
		}
		printf("language glyphs: \"直连\" %s, \"语言：中文\" %s\n",
			font_covers(&cardsight_font_20, "直连") ? "OK" : "FAIL",
			font_covers(&cardsight_font_16, "语言：中文") ? "OK" : "FAIL");
		if (!font_covers(&cardsight_font_20, "直连") ||
		    !font_covers(&cardsight_font_16, "语言：中文")) {
			failures++;
		}
		/* the tap handler must flip the language and rebuild the tree */
		cardsight_set_lang(CARDSIGHT_LANG_EN);
		show_page(CARDSIGHT_DIRECT);
		language_event(NULL);
		for (uint32_t step = 0U; step < 5U; step++) {
			tick_ms += 10U;
			lv_timer_handler();
		}
		printf("language switch: en -> %s, title=\"%s\" %s\n",
			cardsight_lang_zh() ? "zh" : "en", lv_label_get_text(ui.header_title),
			cardsight_lang_zh() && strcmp(lv_label_get_text(ui.header_title), "直连") == 0 ?
				"OK" : "FAIL");
		if (!cardsight_lang_zh() || strcmp(lv_label_get_text(ui.header_title), "直连") != 0) {
			failures++;
		}
		return failures != 0 ? 1 : 0;
	}
	return 0;
}
