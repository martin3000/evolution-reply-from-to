/*
 * evolution-reply-from-to: choose the sender address for a reply.
 *
 * Pure selection logic without GTK, so it can be unit tested on its own.
 */
#ifndef RFT_PICK_H
#define RFT_PICK_H

#include <camel/camel.h>

G_BEGIN_DECLS

gchar *		rft_pick_from_address	(CamelInternetAddress *to,
					 const gchar * const *domains);
gchar *		rft_pick_from_header	(const gchar *raw_to,
					 const gchar * const *domains);
gchar *		rft_normalize_domain	(const gchar *domain);
gchar **	rft_parse_domain_list	(const gchar *text);
gchar *		rft_address_domain	(const gchar *address);

G_END_DECLS

#endif /* RFT_PICK_H */
