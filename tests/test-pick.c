/*
 * Unit tests for the address selection and the settings file.
 */
#include <glib/gstdio.h>

#include "rft-config.h"
#include "rft-pick.h"

static const gchar *const ONE_DOMAIN[] = { "example.org", NULL };
static const gchar *const TWO_DOMAINS[] = { "example.org", "example.net", NULL };

/**
 * pick_from_message:
 * @raw: a complete RFC 822 message
 * @domains: accepted domains
 *
 * Parses @raw like Evolution does and picks from its "To:" recipients.
 *
 * Returns: (transfer full) (nullable): the picked address.
 */
static gchar *
pick_from_message (const gchar *raw,
		   const gchar * const *domains)
{
	g_autoptr (CamelMimeMessage) msg = camel_mime_message_new ();
	g_autoptr (CamelStream) stream = camel_stream_mem_new_with_buffer (raw, strlen (raw));

	g_assert_true (camel_data_wrapper_construct_from_stream_sync (
		CAMEL_DATA_WRAPPER (msg), stream, NULL, NULL));

	return rft_pick_from_address (
		camel_mime_message_get_recipients (msg, CAMEL_RECIPIENT_TYPE_TO), domains);
}

/**
 * assert_pick:
 * @raw_to: (nullable): raw "To:" header value
 * @domains: accepted domains
 * @expected: (nullable): expected result
 *
 * Checks rft_pick_from_header() against @expected.
 */
static void
assert_pick (const gchar *raw_to,
	     const gchar * const *domains,
	     const gchar *expected)
{
	g_autofree gchar *got = rft_pick_from_header (raw_to, domains);

	g_assert_cmpstr (got, ==, expected);
}

static void
test_single_match (void)
{
	assert_pick ("Shop Info <shop@example.org>", ONE_DOMAIN, "shop@example.org");
}

static void
test_match_not_first (void)
{
	assert_pick ("a@other.com, \"B\" <b@foreign.de>, c@example.org", ONE_DOMAIN, "c@example.org");
}

static void
test_multiple_matches_first_wins (void)
{
	/* Order in "To:" decides, not the order of the domain list. */
	assert_pick ("x@example.net, y@example.org", TWO_DOMAINS, "x@example.net");
	assert_pick ("y@example.org, x@example.net", TWO_DOMAINS, "y@example.org");
}

static void
test_cc_only (void)
{
	g_autofree gchar *got = pick_from_message (
		"From: someone@foreign.de\r\n"
		"To: me@foreign.de\r\n"
		"Cc: shop@example.org\r\n"
		"Subject: test\r\n\r\nbody\r\n", ONE_DOMAIN);

	g_assert_null (got);
}

static void
test_cc_ignored_when_to_matches (void)
{
	g_autofree gchar *got = pick_from_message (
		"From: someone@foreign.de\r\n"
		"To: b@example.org\r\n"
		"Cc: a@example.org\r\n"
		"Subject: test\r\n\r\nbody\r\n", ONE_DOMAIN);

	g_assert_cmpstr (got, ==, "b@example.org");
}

static void
test_only_foreign (void)
{
	assert_pick ("a@other.com, b@foreign.de", ONE_DOMAIN, NULL);
}

static void
test_to_missing (void)
{
	g_autofree gchar *got = pick_from_message (
		"From: someone@foreign.de\r\n"
		"Subject: no to\r\n\r\nbody\r\n", ONE_DOMAIN);

	g_assert_null (got);
	assert_pick (NULL, ONE_DOMAIN, NULL);
}

static void
test_to_broken (void)
{
	assert_pick ("", ONE_DOMAIN, NULL);
	assert_pick ("<<<", ONE_DOMAIN, NULL);
	assert_pick ("@example.org", ONE_DOMAIN, NULL);
	assert_pick ("undisclosed-recipients:;", ONE_DOMAIN, NULL);
	assert_pick ("just text without address", ONE_DOMAIN, NULL);
}

static void
test_similar_domain (void)
{
	assert_pick ("a@myexample.org", ONE_DOMAIN, NULL);
	assert_pick ("a@example.org.evil.com", ONE_DOMAIN, NULL);
	assert_pick ("a@example.orgx", ONE_DOMAIN, NULL);
	assert_pick ("a@example.com", ONE_DOMAIN, NULL);
}

static void
test_subdomain (void)
{
	assert_pick ("a@mail.example.org", ONE_DOMAIN, NULL);
}

static void
test_case (void)
{
	/* The local part is returned as written; only the domain is folded. */
	assert_pick ("Shop@EXAMPLE.Org", ONE_DOMAIN, "Shop@EXAMPLE.Org");
}

static void
test_encoded_names (void)
{
	assert_pick ("=?UTF-8?Q?M=C3=BCller_GmbH?= <mueller@example.org>", ONE_DOMAIN,
		"mueller@example.org");
	/* A display name that looks like a matching address must not count. */
	assert_pick ("=?UTF-8?Q?boss@example.org?= <attacker@evil.com>", ONE_DOMAIN, NULL);
	assert_pick ("\"boss@example.org\" <attacker@evil.com>", ONE_DOMAIN, NULL);
	assert_pick ("\"Doe, John\" <john@example.org>", ONE_DOMAIN, "john@example.org");
}

static void
test_group_syntax (void)
{
	/* Camel 3.52 mis-parses the last member of a group ("<b@...>" ends up
	 * as the name, ";" as the address). It is then skipped, never replaced
	 * by a foreign address; members before it are parsed correctly. */
	assert_pick ("Team: a@foreign.de, b@example.org;", ONE_DOMAIN, NULL);
	assert_pick ("Team: b@example.org, a@foreign.de;", ONE_DOMAIN, "b@example.org");
}

static void
test_no_domains (void)
{
	static const gchar *const none[] = { NULL };

	assert_pick ("a@example.org", none, NULL);
	assert_pick ("a@example.org", NULL, NULL);
}

static void
test_domain_list (void)
{
	g_auto (GStrv) list = rft_parse_domain_list (" Example.ORG, @example.net;example.org. \tbad@x, ,");

	g_assert_cmpuint (g_strv_length (list), ==, 2);
	g_assert_cmpstr (list[0], ==, "example.org");
	g_assert_cmpstr (list[1], ==, "example.net");

	g_strfreev (g_steal_pointer (&list));
	list = rft_parse_domain_list (NULL);
	g_assert_cmpuint (g_strv_length (list), ==, 0);
}

static void
test_config_roundtrip (void)
{
	g_autofree gchar *path = rft_config_path ();
	g_auto (GStrv) domains = NULL;
	g_autoptr (GError) error = NULL;
	static const gchar *const two[] = { "example.org", "example.net", NULL };

	g_unlink (path);

	/* Unknown account: off by default. */
	g_assert_false (rft_config_load ("acc-1", &domains));
	g_assert_null (domains);

	g_assert_true (rft_config_save ("acc-1", TRUE, two, &error));
	g_assert_no_error (error);
	g_assert_true (rft_config_save ("acc-2", FALSE, NULL, &error));

	g_assert_true (rft_config_load ("acc-1", &domains));
	g_assert_cmpuint (g_strv_length (domains), ==, 2);
	g_assert_cmpstr (domains[1], ==, "example.net");
	g_strfreev (g_steal_pointer (&domains));

	g_assert_false (rft_config_load ("acc-2", &domains));
	g_assert_null (domains);

	/* Clearing the list returns acc-1 to the default domain. */
	g_assert_true (rft_config_save ("acc-1", TRUE, NULL, &error));
	g_assert_true (rft_config_load ("acc-1", &domains));
	g_assert_null (domains);
}

int
main (int argc,
      char **argv)
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/pick/single-match", test_single_match);
	g_test_add_func ("/pick/match-not-first", test_match_not_first);
	g_test_add_func ("/pick/multiple-matches", test_multiple_matches_first_wins);
	g_test_add_func ("/pick/cc-only", test_cc_only);
	g_test_add_func ("/pick/cc-ignored", test_cc_ignored_when_to_matches);
	g_test_add_func ("/pick/only-foreign", test_only_foreign);
	g_test_add_func ("/pick/to-missing", test_to_missing);
	g_test_add_func ("/pick/to-broken", test_to_broken);
	g_test_add_func ("/pick/similar-domain", test_similar_domain);
	g_test_add_func ("/pick/subdomain", test_subdomain);
	g_test_add_func ("/pick/case", test_case);
	g_test_add_func ("/pick/encoded-names", test_encoded_names);
	g_test_add_func ("/pick/group-syntax", test_group_syntax);
	g_test_add_func ("/pick/no-domains", test_no_domains);
	g_test_add_func ("/config/domain-list", test_domain_list);
	g_test_add_func ("/config/roundtrip", test_config_roundtrip);

	return g_test_run ();
}
