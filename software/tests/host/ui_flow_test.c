// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file ui_flow_test.c
 * @brief Automated host UI navigation, interaction, state-transition and layout test suite.
 *
 * Compiles the real LVGL stack, all CardSight UI pages/dialogs and diagnostics_validate.c
 * against controllable host stubs that capture every send_request() emitted by user actions.
 */

#include "app/diagnostics.h"
#include "ui/ui_private.h"

#include <bits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIM_WIDTH  240
#define SIM_HEIGHT 284

static struct cardsight_state model;
static uint8_t framebuffer[SIM_WIDTH * SIM_HEIGHT * 3U] __attribute__((aligned(64)));
static uint32_t tick_ms;
static lv_display_t *sim_display;

static struct cardsight_request last_request;
static uint32_t request_count;
static int total_failures;
static int log_error_count;

#define EXPECT(cond, fmt, ...)                                                                     \
	do {                                                                                       \
		if (!(cond)) {                                                                     \
			fprintf(stderr, "FAIL [%s:%d]: " fmt "\n", __func__, __LINE__,             \
				##__VA_ARGS__);                                                    \
			total_failures++;                                                          \
		}                                                                                  \
	} while (0)

static uint32_t sim_tick(void)
{
	return tick_ms;
}

void log_print(int level, const char *module, const char *format, ...)
{
	va_list arguments;

	if (level <= 1) {
		log_error_count++;
	}
	fprintf(stderr, "[%s] ", module != NULL ? module : "log");
	va_start(arguments, format);
	vfprintf(stderr, format, arguments);
	va_end(arguments);
}

void cardsight_snapshot(struct cardsight_state *state)
{
	*state = model;
}

void send_request(const struct cardsight_request *request)
{
	last_request = *request;
	request_count++;
}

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

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
	(void)area;
	(void)pixels;
	lv_display_flush_ready(display);
}

static void reset_requests(void)
{
	memset(&last_request, 0, sizeof(last_request));
	request_count = 0U;
}

static void pump_lvgl(uint32_t steps)
{
	for (uint32_t step = 0U; step < steps; step++) {
		tick_ms += 20U;
		lv_timer_handler();
	}
	if (ui.screen != NULL) {
		lv_obj_update_layout(ui.screen);
	}
	if (sim_display != NULL) {
		lv_refr_now(sim_display);
	}
}

static void seed_card_32g(void)
{
	static const char *const types[] = { "FAT32", "exFAT", "ext4" };
	static const char *const labels[] = { "BOOT", "PHOTOS", "LINUX" };

	memset(&model, 0, sizeof(model));
	model.card_present = true;
	model.card_writable = true;
	model.card_info_valid = true;
	model.progress = -1;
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
}

static void seed_files_root(uint32_t partition)
{
	model.files.valid = true;
	model.files.partition = partition;
	model.files.error = 0;
	snprintf(model.files.path, sizeof(model.files.path), "/");
	model.files.count = 2U;
	model.files.total = 2U;
	snprintf(model.files.entries[0].name, sizeof(model.files.entries[0].name), "DCIM");
	model.files.entries[0].dir = true;
	model.files.entries[0].size = 0U;
	snprintf(model.files.entries[1].name, sizeof(model.files.entries[1].name), "README.md");
	model.files.entries[1].dir = false;
	model.files.entries[1].size = 1234U;
}

static void seed_files_dcim(uint32_t partition)
{
	model.files.valid = true;
	model.files.partition = partition;
	model.files.error = 0;
	snprintf(model.files.path, sizeof(model.files.path), "/DCIM");
	model.files.count = 1U;
	model.files.total = 1U;
	snprintf(model.files.entries[0].name, sizeof(model.files.entries[0].name), "IMG_0001.JPG");
	model.files.entries[0].dir = false;
	model.files.entries[0].size = 4200000U;
}

static lv_obj_t *find_label_exact(lv_obj_t *object, const char *text)
{
	if (object == NULL) {
		return NULL;
	}
	for (uint32_t index = 0U; index < lv_obj_get_child_count(object); index++) {
		lv_obj_t *child = lv_obj_get_child(object, (int32_t)index);
		lv_obj_t *found;

		if (lv_obj_check_type(child, &lv_label_class) &&
		    strcmp(lv_label_get_text(child), text) == 0) {
			return child;
		}
		found = find_label_exact(child, text);
		if (found != NULL) {
			return found;
		}
	}
	return NULL;
}

static lv_obj_t *find_clickable_with_text(lv_obj_t *object, const char *text)
{
	lv_obj_t *node = find_label_exact(object, text);

	while (node != NULL && !lv_obj_is_clickable(node)) {
		node = lv_obj_get_parent(node);
	}
	return node;
}

static lv_obj_t *find_clickable_containing(lv_obj_t *object, const char *substr)
{
	if (object == NULL) {
		return NULL;
	}
	for (uint32_t index = 0U; index < lv_obj_get_child_count(object); index++) {
		lv_obj_t *child = lv_obj_get_child(object, (int32_t)index);
		lv_obj_t *found;

		if (lv_obj_check_type(child, &lv_label_class) &&
		    strstr(lv_label_get_text(child), substr) != NULL) {
			lv_obj_t *ancestor = lv_obj_get_parent(child);

			while (ancestor != NULL && !lv_obj_is_clickable(ancestor)) {
				ancestor = lv_obj_get_parent(ancestor);
			}
			if (ancestor != NULL) {
				return ancestor;
			}
		}
		found = find_clickable_containing(child, substr);
		if (found != NULL) {
			return found;
		}
	}
	return NULL;
}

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

static void click_obj(lv_obj_t *object)
{
	EXPECT(object != NULL, "attempted to click NULL object");
	if (object != NULL) {
		lv_obj_send_event(object, LV_EVENT_CLICKED, NULL);
		pump_lvgl(3U);
	}
}

static void test_tab_navigation_and_layout(void)
{
	static const char *const titles_en[APP_TAB_COUNT] = {
		"Direct", "Proxy", "Disk", "Files", "Info"
	};
	static const char *const titles_zh[APP_TAB_COUNT] = {
		"直连", "代理", "磁盘", "文件", "信息"
	};

	seed_card_32g();
	cardsight_set_lang(CARDSIGHT_LANG_EN);
	ui.mode = CARDSIGHT_DIRECT;
	cardsight_ui_refresh(NULL);
	pump_lvgl(3U);

	for (uint32_t idx = 0U; idx < APP_TAB_COUNT; idx++) {
		int vfail = 0;

		click_obj(ui.tab_buttons[idx]);
		EXPECT(ui.mode == (enum cardsight_mode)idx, "tab %u mode mismatch (%d)", idx,
			(int)ui.mode);
		EXPECT(strcmp(lv_label_get_text(ui.header_title), titles_en[idx]) == 0,
			"tab %u EN title expected '%s', got '%s'", idx, titles_en[idx],
			lv_label_get_text(ui.header_title));
		for (uint32_t t = 0U; t < APP_TAB_COUNT; t++) {
			EXPECT(lv_obj_is_hidden(ui.tiles[t]) == (t != idx),
				"tile %u visibility mismatch when tab %u active", t, idx);
		}
		validate_active_page(titles_en[idx], &vfail);
		EXPECT(vfail == 0, "layout validation failed on EN tab %s (%d)", titles_en[idx],
			vfail);
	}

	/* Switch to Chinese and verify every tab title and layout */
	cardsight_set_lang(CARDSIGHT_LANG_ZH);
	cardsight_ui_refresh(NULL);
	pump_lvgl(3U);
	for (uint32_t idx = 0U; idx < APP_TAB_COUNT; idx++) {
		int vfail = 0;

		click_obj(ui.tab_buttons[idx]);
		EXPECT(strcmp(lv_label_get_text(ui.header_title), titles_zh[idx]) == 0,
			"tab %u ZH title expected '%s', got '%s'", idx, titles_zh[idx],
			lv_label_get_text(ui.header_title));
		validate_active_page(titles_zh[idx], &vfail);
		EXPECT(vfail == 0, "layout validation failed on ZH tab %s (%d)", titles_zh[idx],
			vfail);
	}

	EXPECT(font_covers(&cardsight_font_20, "直连代理磁盘文件信息设置格式化"),
		"font_20 missing Chinese header glyphs");
	EXPECT(font_covers(&cardsight_font_16, "等待主机已连接连接安全停止识别中无卡语言：中文"),
		"font_16 missing Chinese status glyphs");
}

static void test_direct_page_usb_lifecycle(void)
{
	lv_obj_t *btn;

	cardsight_set_lang(CARDSIGHT_LANG_EN);
	seed_card_32g();
	model.card_present = false;
	model.partition_count = 0U;
	ui.mode = CARDSIGHT_DIRECT;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);

	EXPECT(strstr(lv_label_get_text(ui.direct_status), "No card detected") != NULL,
		"expected No card detected, got '%s'", lv_label_get_text(ui.direct_status));
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_DIRECT], "Connect USB");
	EXPECT(btn != NULL && lv_obj_has_state(btn, LV_STATE_DISABLED),
		"Connect USB should be disabled with no card");

	/* Detecting state updates both spinner and header via cardsight_ui_runtime() */
	model.card_detecting = true;
	cardsight_ui_runtime(NULL);
	pump_lvgl(2U);
	EXPECT(!lv_obj_is_hidden(ui.detecting_card), "detecting_card should be visible");
	EXPECT(strcmp(lv_label_get_text(ui.header_status), "Identifying") == 0,
		"header_status should update to Identifying, got '%s'",
		lv_label_get_text(ui.header_status));

	/* Card inserted -> ready to connect */
	seed_card_32g();
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	EXPECT(lv_obj_is_hidden(ui.detecting_card), "detecting_card should hide after scan");
	EXPECT(strstr(lv_label_get_text(ui.direct_status), "Ready to connect") != NULL,
		"expected Ready to connect, got '%s'", lv_label_get_text(ui.direct_status));

	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_DIRECT], "Connect USB");
	EXPECT(btn != NULL && !lv_obj_has_state(btn, LV_STATE_DISABLED),
		"Connect USB should be enabled with card");
	reset_requests();
	click_obj(btn);
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_START_DIRECT,
		"Connect USB should emit START_DIRECT (count=%u type=%d)", request_count,
		(int)last_request.type);

	/* Running but waiting for host */
	model.running = true;
	model.configured = false;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	EXPECT(strstr(lv_label_get_text(ui.direct_status), "Waiting for host") != NULL,
		"expected Waiting for host, got '%s'", lv_label_get_text(ui.direct_status));

	/* Host configured + live transfer rates via runtime pass */
	model.configured = true;
	model.read_rate = 4U * 1024U * 1024U;
	model.write_rate = 512U * 1024U;
	cardsight_ui_runtime(NULL);
	pump_lvgl(2U);
	EXPECT(strstr(lv_label_get_text(ui.direct_status), "Connected") != NULL,
		"expected Connected, got '%s'", lv_label_get_text(ui.direct_status));
	EXPECT(strcmp(lv_label_get_text(ui.rate_read), "Read 4M/s") == 0,
		"unexpected read rate '%s'", lv_label_get_text(ui.rate_read));
	EXPECT(strcmp(lv_label_get_text(ui.rate_write), "Write 512K/s") == 0,
		"unexpected write rate '%s'", lv_label_get_text(ui.rate_write));

	/* Safe stop emits STOP */
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_DIRECT], "Stop safely");
	reset_requests();
	click_obj(btn);
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_STOP,
		"Stop safely should emit STOP");
}

static void test_proxy_page_selection_and_start(void)
{
	lv_obj_t *row_p1;
	lv_obj_t *row_p2;
	lv_obj_t *row_p3;

	cardsight_set_lang(CARDSIGHT_LANG_EN);
	seed_card_32g();
	ui.mode = CARDSIGHT_PROXY;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);

	/* Initially all 3 partitions selected, and P3 is read-only -> Start proxy (RO) */
	EXPECT(ui.selected == 0x7U, "initial selection expected 0x7, got 0x%x",
		(unsigned int)ui.selected);
	EXPECT(find_label_exact(ui.proxy_start, "Start proxy (RO)") != NULL,
		"expected Start proxy (RO) when P3 selected");

	row_p3 = find_clickable_containing(ui.tiles[CARDSIGHT_PROXY], "P3");
	click_obj(row_p3);
	EXPECT(ui.selected == 0x3U, "deselecting P3 expected 0x3, got 0x%x",
		(unsigned int)ui.selected);
	EXPECT(find_label_exact(ui.proxy_start, "Start proxy (RW)") != NULL,
		"expected Start proxy (RW) with only P1+P2");

	/* Deselect P1 and P2 -> disabled button with Choose a partition */
	row_p1 = find_clickable_containing(ui.tiles[CARDSIGHT_PROXY], "P1");
	row_p2 = find_clickable_containing(ui.tiles[CARDSIGHT_PROXY], "P2");
	click_obj(row_p1);
	click_obj(row_p2);
	EXPECT(ui.selected == 0U, "all deselected expected 0, got 0x%x", (unsigned int)ui.selected);
	EXPECT(find_label_exact(ui.proxy_start, "Choose a partition") != NULL,
		"expected Choose a partition when none selected");
	EXPECT(lv_obj_has_state(ui.proxy_start, LV_STATE_DISABLED),
		"proxy start should be disabled when nothing selected");

	/* Re-select P2 only and start proxy */
	click_obj(row_p2);
	EXPECT(ui.selected == 0x2U, "re-selecting P2 expected 0x2, got 0x%x",
		(unsigned int)ui.selected);
	EXPECT(!lv_obj_has_state(ui.proxy_start, LV_STATE_DISABLED),
		"proxy start should be enabled with P2 selected");

	reset_requests();
	click_obj(ui.proxy_start);
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_START_PROXY &&
		last_request.selected == 0x2U,
		"Start proxy emitted wrong request (count=%u type=%d mask=0x%x)", request_count,
		(int)last_request.type, (unsigned int)last_request.selected);
}

static void test_manage_format_and_layout_flows(void)
{
	lv_obj_t *btn;
	int vfail = 0;

	cardsight_set_lang(CARDSIGHT_LANG_EN);
	seed_card_32g();
	ui.mode = CARDSIGHT_MANAGE;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);

	/* Open P1 detail view */
	btn = find_clickable_containing(ui.tiles[CARDSIGHT_MANAGE], "P1");
	click_obj(btn);
	EXPECT(ui.manage_detail && ui.manage_partition == 1U, "should enter manage_detail for P1");
	EXPECT(ui.tabbar == NULL && find_clickable_with_text(ui.bar, "Back") != NULL,
		"bottom bar should become Back on manage_detail");
	validate_active_page("manage-detail", &vfail);
	EXPECT(vfail == 0, "manage-detail layout validation failed (%d)", vfail);

	/* Open format dialog for FAT32 and test double-click guard */
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_MANAGE], "Format FAT32");
	click_obj(btn);
	EXPECT(ui.format_dialog_open && ui.format_dialog != NULL, "format dialog should open");
	EXPECT(cardsight_validate_ui() == 0, "format dialog layout validation failed");
	{
		lv_obj_t *first_dialog = ui.format_dialog;

		lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
		pump_lvgl(2U);
		EXPECT(ui.format_dialog == first_dialog,
			"double-tap must not replace/leak open format_dialog");
	}

	/* Cancel format dialog */
	btn = find_clickable_with_text(ui.format_dialog, "Back");
	click_obj(btn);
	EXPECT(!ui.format_dialog_open && ui.format_dialog == NULL, "format dialog should close");

	/* Reopen for exFAT and submit full format */
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_MANAGE], "Format exFAT");
	click_obj(btn);
	reset_requests();
	btn = find_clickable_with_text(ui.format_dialog, "Full format");
	click_obj(btn);
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_FORMAT &&
		last_request.partition == 1U && last_request.content == BLK_PARTITION_EXFAT &&
		last_request.full == true,
		"Full format request mismatch");
	EXPECT(!ui.format_dialog_open && !ui.manage_detail,
		"format start should close dialog and detail");
	EXPECT(ui.tabbar != NULL, "tabbar should be restored after format start");

	/* Open whole-card layout editor */
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_MANAGE], "Format whole card");
	click_obj(btn);
	EXPECT(ui.layout_editor, "should enter layout_editor");
	EXPECT(strcmp(lv_label_get_text(ui.header_title), "Format") == 0,
		"layout editor header expected Format, got '%s'",
		lv_label_get_text(ui.header_title));
	vfail = 0;
	validate_active_page("layout-editor", &vfail);
	EXPECT(vfail == 0, "layout editor validation failed (%d)", vfail);

	/* Switch table to GPT and filesystem to exFAT */
	click_obj(find_clickable_with_text(ui.tiles[CARDSIGHT_MANAGE], "GPT"));
	EXPECT(ui.layout_table == BLK_PARTITION_TABLE_GPT, "layout table should switch to GPT");
	click_obj(find_clickable_with_text(ui.tiles[CARDSIGHT_MANAGE], "exFAT"));
	EXPECT(ui.layout_content[0] == BLK_PARTITION_EXFAT, "layout fs should switch to exFAT");

	/* Back exits layout editor without sending request */
	reset_requests();
	click_obj(find_clickable_with_text(ui.bar, "Back"));
	EXPECT(!ui.layout_editor && request_count == 0U && ui.tabbar != NULL,
		"Back from layout editor should restore tab bar with 0 requests");

	/* Re-enter and trigger long-press on Hold to format */
	click_obj(find_clickable_with_text(ui.tiles[CARDSIGHT_MANAGE], "Format whole card"));
	EXPECT(ui.layout_apply != NULL, "layout_apply button missing");
	reset_requests();
	lv_obj_send_event(ui.layout_apply, LV_EVENT_LONG_PRESSED, NULL);
	pump_lvgl(3U);
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_LAYOUT &&
		last_request.table == BLK_PARTITION_TABLE_GPT &&
		last_request.entries[0].content == BLK_PARTITION_EXFAT,
		"long press should emit LAYOUT request with GPT/exFAT");
	EXPECT(!ui.layout_editor && ui.tabbar != NULL, "layout apply should exit editor");
}

static void test_files_navigation_and_back(void)
{
	lv_obj_t *btn;

	cardsight_set_lang(CARDSIGHT_LANG_EN);
	seed_card_32g();
	/* Mark P3 unreadable to confirm disabled state */
	model.partitions[2].status = -ENOTSUP;
	ui.mode = CARDSIGHT_FILES;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);

	btn = find_clickable_containing(ui.tiles[CARDSIGHT_FILES], "P3");
	EXPECT(btn != NULL && lv_obj_has_state(btn, LV_STATE_DISABLED),
		"unreadable partition row should be disabled");

	/* Click P2 to enter root directory */
	reset_requests();
	btn = find_clickable_containing(ui.tiles[CARDSIGHT_FILES], "P2");
	click_obj(btn);
	EXPECT(ui.files_detail && ui.files_partition == 2U && strcmp(ui.files_path, "/") == 0,
		"should enter files_detail on P2 '/'");
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_LIST &&
		last_request.partition == 2U && strcmp(last_request.path, "/") == 0,
		"entering P2 should request LIST /");
	EXPECT(ui.tabbar == NULL && find_clickable_with_text(ui.bar, "Back") != NULL,
		"files_detail should swap bottom bar to Back");

	/* Deliver root listing snapshot and enter subdirectory DCIM */
	seed_files_root(2U);
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	EXPECT(strcmp(lv_label_get_text(ui.header_count), "2 items") == 0,
		"header_count expected '2 items', got '%s'", lv_label_get_text(ui.header_count));
	EXPECT(cardsight_validate_ui() == 0, "files root layout validation failed");

	reset_requests();
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_FILES], "DCIM");
	click_obj(btn);
	EXPECT(strcmp(ui.files_path, "/DCIM") == 0, "files_path expected /DCIM, got '%s'",
		ui.files_path);
	EXPECT(request_count == 1U && last_request.type == CARDSIGHT_REQUEST_LIST &&
		strcmp(last_request.path, "/DCIM") == 0,
		"clicking DCIM should request LIST /DCIM");

	/* Deliver /DCIM listing and use ".." to go back to "/" */
	seed_files_dcim(2U);
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	reset_requests();
	btn = find_clickable_with_text(ui.tiles[CARDSIGHT_FILES], "..");
	click_obj(btn);
	EXPECT(ui.files_detail && strcmp(ui.files_path, "/") == 0,
		"clicking '..' should return to '/'");
	EXPECT(request_count == 1U && strcmp(last_request.path, "/") == 0,
		"going back to '/' should request LIST /");

	/* Click bottom Back at "/" -> return to partition picker and restore tabbar */
	seed_files_root(2U);
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	click_obj(find_clickable_with_text(ui.bar, "Back"));
	EXPECT(!ui.files_detail && ui.tabbar != NULL,
		"Back at '/' should exit files_detail and restore tabbar");

	/* Programmatic show_page() while in files_detail must cleanly exit subpage & restore tabbar */
	click_obj(find_clickable_containing(ui.tiles[CARDSIGHT_FILES], "P2"));
	EXPECT(ui.files_detail && ui.tabbar == NULL, "re-entering files_detail failed");
	show_page(CARDSIGHT_INFO);
	pump_lvgl(3U);
	EXPECT(!ui.files_detail && ui.mode == CARDSIGHT_INFO && ui.tabbar != NULL,
		"show_page away from files_detail must clear files_detail and restore tabbar");
}

static void test_dialogs_busy_hotplug_and_card_swap(void)
{
	lv_obj_t *btn;

	cardsight_set_lang(CARDSIGHT_LANG_EN);
	seed_card_32g();
	ui.mode = CARDSIGHT_DIRECT;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);

	/* 1. Settings sheet open, language toggle, validation and close */
	settings_open_async(NULL);
	pump_lvgl(2U);
	EXPECT(ui.settings_dialog != NULL, "settings_dialog should open");
	EXPECT(cardsight_validate_ui() == 0, "settings_dialog validation failed");
	btn = find_clickable_with_text(ui.settings_dialog, "Language: English");
	click_obj(btn);
	EXPECT(cardsight_lang_zh() && ui.settings_dialog == NULL,
		"language toggle should switch to ZH and close settings");
	EXPECT(strcmp(lv_label_get_text(ui.header_title), "直连") == 0,
		"header should rebuild in ZH after toggle");

	/* 2. Error sheet open & close regression: ui.detecting_card must survive! */
	model.error = -EIO;
	model.request = CARDSIGHT_REQUEST_SCAN;
	snprintf(model.operation, sizeof(model.operation), "Card read/write error");
	snprintf(model.card_error, sizeof(model.card_error), "CMD18 timeout");
	ui.dismissed_error = 0;
	cardsight_ui_refresh(NULL);
	pump_lvgl(3U);
	EXPECT(ui.error_dialog != NULL, "error_dialog should open on error");
	EXPECT(cardsight_validate_ui() == 0, "error_dialog validation failed");
	btn = find_clickable_with_text(ui.error_dialog, "返回");
	click_obj(btn);
	EXPECT(ui.error_dialog == NULL && ui.dismissed_error == -EIO,
		"error_dialog should dismiss and record dismissed_error");
	EXPECT(ui.detecting_card != NULL,
		"REGRESSION: error_close_event must NOT clear ui.detecting_card");
	model.error = 0;
	model.card_error[0] = '\0';

	/* 3. Busy banner blocks tab switches and updates progress */
	model.busy = true;
	model.progress = 25;
	snprintf(model.operation, sizeof(model.operation), "Formatting");
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	EXPECT(ui.banner != NULL, "busy banner should appear");
	EXPECT(strcmp(lv_label_get_text(ui.banner_label), "Formatting 25%") == 0,
		"banner text expected 'Formatting 25%%', got '%s'",
		lv_label_get_text(ui.banner_label));
	click_obj(ui.tab_buttons[CARDSIGHT_INFO]);
	EXPECT(ui.mode == CARDSIGHT_DIRECT, "tab click must be ignored while busy");
	model.progress = 80;
	cardsight_ui_runtime(NULL);
	pump_lvgl(1U);
	EXPECT(strcmp(lv_label_get_text(ui.banner_label), "Formatting 80%") == 0,
		"banner progress should update in place to 80%%");
	model.busy = false;
	model.progress = -1;

	/* 4. Card removal while inside manage_detail + format_dialog clears all subpage flags */
	ui.mode = CARDSIGHT_MANAGE;
	ui.manage_detail = true;
	ui.manage_partition = 1U;
	ui.format_dialog_open = true;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	EXPECT(ui.manage_detail && ui.format_dialog != NULL, "setup manage+format failed");

	model.card_present = false;
	model.partition_count = 0U;
	model.sectors = 0U;
	cardsight_ui_refresh(NULL);
	pump_lvgl(2U);
	EXPECT(!ui.manage_detail && !ui.layout_editor && !ui.files_detail &&
		!ui.format_dialog_open && ui.format_dialog == NULL && ui.tabbar != NULL,
		"card removal must exit all subpages/dialogs and restore tabbar");

	/* 5. Card swap (32 GB -> 64 GB, 2 partitions) must select new partitions on FIRST refresh */
	seed_card_32g();
	cardsight_ui_refresh(NULL);
	pump_lvgl(1U);
	EXPECT(ui.selected == 0x7U, "32G card should select 3 partitions");

	model.sectors = 124735488U;
	model.partition_count = 2U;
	cardsight_ui_refresh(NULL);
	pump_lvgl(1U);
	EXPECT(ui.selected == 0x3U && ui.selection_initialized,
		"card swap must immediately select new card partitions (got 0x%x)",
		(unsigned int)ui.selected);

	/* 6. Repeated rebuild stability & fade buffer guard integrity */
	for (uint32_t round = 0U; round < 20U; round++) {
		cardsight_set_lang((round & 1U) != 0U ? CARDSIGHT_LANG_EN : CARDSIGHT_LANG_ZH);
		ui.mode = (enum cardsight_mode)(round % APP_TAB_COUNT);
		cardsight_ui_refresh(NULL);
		pump_lvgl(1U);
	}
	EXPECT(ui_list_fades_check() == 0, "list fade guard corrupted after 20 rebuilds");
}

int main(void)
{
	lv_init();
	lv_tick_set_cb(sim_tick);
	sim_display = lv_display_create(SIM_WIDTH, SIM_HEIGHT);
	lv_display_set_color_format(sim_display, LV_COLOR_FORMAT_RGB888);
	lv_display_set_buffers(sim_display, framebuffer, NULL, sizeof(framebuffer),
		LV_DISPLAY_RENDER_MODE_FULL);
	lv_display_set_flush_cb(sim_display, flush);

	test_tab_navigation_and_layout();
	test_direct_page_usb_lifecycle();
	test_proxy_page_selection_and_start();
	test_manage_format_and_layout_flows();
	test_files_navigation_and_back();
	test_dialogs_busy_hotplug_and_card_swap();

	if (total_failures != 0) {
		fprintf(stderr, "ui_flow_test: %d failures (log errors: %d)\n", total_failures,
			log_error_count);
		return 1;
	}
	printf("ui_flow_test: PASS (all UI navigation, interaction and regression checks ok)\n");
	return 0;
}
