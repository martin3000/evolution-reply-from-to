/*
 * evolution-reply-from-to: choose the sender address for a reply.
 */
#include "rft-pick.h"

#include <string.h>

/**
 * rft_normalize_domain:
 * @domain: a domain as typed by the user, e.g. " @Example.ORG. "
 *
 * Trims whitespace, a leading '@' and a trailing dot, and lowercases the
 * result, so configured domains compare reliably.
 *
 * Returns: (transfer full) (nullable): the normalized domain, or %NULL if
 *   nothing usable is left.
 */
gchar *
rft_normalize_domain (const gchar *domain)
{
	gchar *copy, *start, *result;
	gsize len;

	if (!domain)
		return NULL;

	copy = g_strstrip (g_strdup (domain));
	start = copy;
	while (*start == '@')
		start++;

	len = strlen (start);
	/* A fully qualified "example.org." means the same as "example.org". */
	while (len > 0 && start[len - 1] == '.')
		start[--len] = '\0';

	result = (*start && !strchr (start, '@') && !strchr (start, ' ')) ?
		g_ascii_strdown (start, -1) : NULL;
	g_free (copy);

	return result;
}

/**
 * rft_parse_domain_list:
 * @text: (nullable): domains separated by commas, semicolons or whitespace
 *
 * Splits and normalizes a domain list as entered on the configuration page.
 * Invalid entries and duplicates are dropped.
 *
 * Returns: (transfer full): a %NULL-terminated array, possibly empty.
 */
gchar **
rft_parse_domain_list (const gchar *text)
{
	GPtrArray *out = g_ptr_array_new ();
	gchar **parts;

	parts = g_regex_split_simple ("[,;\\s]+", text ? text : "", 0, 0);
	for (gchar **p = parts; *p; p++) {
		gchar *d = rft_normalize_domain (*p);
		gboolean dup = FALSE;

		if (!d)
			continue;
		for (guint i = 0; i < out->len && !dup; i++)
			dup = g_str_equal (out->pdata[i], d);
		if (dup)
			g_free (d);
		else
			g_ptr_array_add (out, d);
	}
	g_strfreev (parts);

	g_ptr_array_add (out, NULL);
	return (gchar **) g_ptr_array_free (out, FALSE);
}

/**
 * rft_address_domain:
 * @address: (nullable): a bare address ("local@domain")
 *
 * Returns: (transfer full) (nullable): the lowercased domain part, or %NULL
 *   if @address has no non-empty local part and domain.
 */
gchar *
rft_address_domain (const gchar *address)
{
	const gchar *at;

	if (!address)
		return NULL;

	/* The last '@' separates the domain; a quoted local part may hold more. */
	at = strrchr (address, '@');
	if (!at || at == address || !at[1])
		return NULL;

	return rft_normalize_domain (at + 1);
}

/**
 * rft_pick_from_address:
 * @to: (nullable): the parsed "To:" recipients of the original message
 * @domains: (nullable): normalized domains configured for the account
 *
 * Returns the first "To:" address whose domain equals one of @domains.
 * The comparison is exact and case-insensitive; subdomains do not match,
 * so an address of a foreign domain is never returned.
 *
 * Returns: (transfer full) (nullable): the bare address, or %NULL if none
 *   matches.
 */
gchar *
rft_pick_from_address (CamelInternetAddress *to,
		       const gchar * const *domains)
{
	const gchar *addr = NULL;

	if (!to || !domains || !*domains)
		return NULL;

	for (gint i = 0; camel_internet_address_get (to, i, NULL, &addr); i++) {
		g_autofree gchar *domain = rft_address_domain (addr);

		if (domain && g_strv_contains (domains, domain))
			return g_strdup (addr);
	}

	return NULL;
}

/**
 * rft_pick_from_header:
 * @raw_to: (nullable): a raw "To:" header value, RFC 2047 encoding allowed
 * @domains: (nullable): normalized domains configured for the account
 *
 * Convenience wrapper around rft_pick_from_address() that parses the header
 * with Camel first. Used by the unit tests.
 *
 * Returns: (transfer full) (nullable): the bare address, or %NULL.
 */
gchar *
rft_pick_from_header (const gchar *raw_to,
		      const gchar * const *domains)
{
	g_autoptr (CamelInternetAddress) to = NULL;

	if (!raw_to)
		return NULL;

	to = camel_internet_address_new ();
	if (camel_address_decode (CAMEL_ADDRESS (to), raw_to) <= 0)
		return NULL;

	return rft_pick_from_address (to, domains);
}
