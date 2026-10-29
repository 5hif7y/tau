#include "coding/attachments.h"
#include "support/test_fixture.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static void test_text_attachment(void) {
	const char *paths[] = {"ai/anthropic_text.sse"};
	tau_ai_message message;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_attachments_build_message(TAU_TEST_FIXTURE_DIR, paths, 1, NULL,
												   "summarize", &message, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(message.role, TAU_AI_ROLE_USER);
	TAU_CHECK_INT_EQ(message.content_len, 1);
	TAU_CHECK_INT_EQ(message.content[0].type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK(strstr(message.content[0].text, "<file name=\"") != NULL);
	TAU_CHECK(strstr(message.content[0].text, "ai/anthropic_text.sse") != NULL);
	TAU_CHECK(strstr(message.content[0].text, "</file>\nsummarize") != NULL);
	TAU_CHECK(strstr(message.content[0].text, "event:") != NULL);
	tau_ai_message_free(&message);
}

static void test_image_attachment(void) {
	const char *paths[] = {"images/1x1.png"};
	tau_ai_message message;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_attachments_build_message(TAU_TEST_FIXTURE_DIR, paths, 1, NULL, NULL,
												   &message, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(message.content_len, 2);
	TAU_CHECK_INT_EQ(message.content[0].type, TAU_AI_CONTENT_TEXT);
	TAU_CHECK(strstr(message.content[0].text, "<file name=\"") != NULL);
	TAU_CHECK(strstr(message.content[0].text, "images/1x1.png\"></file>\n") != NULL);
	TAU_CHECK_INT_EQ(message.content[1].type, TAU_AI_CONTENT_IMAGE);
	TAU_CHECK_STR_EQ(message.content[1].mime_type, "image/png");
	TAU_CHECK(message.content[1].data_len != 0);
	tau_ai_message_free(&message);
}

static void test_empty_and_missing(void) {
	const char *empty[] = {"/dev/null"};
	const char *missing[] = {"does-not-exist.txt"};
	tau_ai_message message;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_attachments_build_message(TAU_TEST_FIXTURE_DIR, empty, 1, NULL, "hi",
												   &message, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(message.content_len, 1);
	TAU_CHECK_STR_EQ(message.content[0].text, "hi");
	tau_ai_message_free(&message);

	TAU_CHECK_INT_EQ(tau_attachments_build_message(TAU_TEST_FIXTURE_DIR, missing, 1, NULL, "hi",
												   &message, &err),
					 TAU_ERR_IO);
	TAU_CHECK(strstr(err.message, "File not found") != NULL);
	tau_ai_message_free(&message);
}

static void test_oversized_webp_omitted(void) {
	const char *paths[] = {"images/wide.webp"};
	tau_ai_message message;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_attachments_build_message(TAU_TEST_FIXTURE_DIR, paths, 1, NULL, "look",
												   &message, &err),
					 TAU_OK);
	TAU_CHECK_INT_EQ(message.content_len, 1);
	TAU_CHECK(strstr(message.content[0].text, "[Image omitted:") != NULL);
	TAU_CHECK(strstr(message.content[0].text, "cannot be resized") != NULL);
	TAU_CHECK(strstr(message.content[0].text, "</file>\nlook") != NULL);
	tau_ai_message_free(&message);
}

int main(void) {
	test_text_attachment();
	test_image_attachment();
	test_empty_and_missing();
	test_oversized_webp_omitted();
	TAU_TEST_REPORT("test_attachments");
}
