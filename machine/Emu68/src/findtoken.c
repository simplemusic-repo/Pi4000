/*
    Copyright © 2019-2025 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#include <support.h>

/* Pi4000: a word of the command line matches a token only when it is the
   whole token ("aga.nosleep"), or begins with a token that ends in '='
   ("aga.chip=1" for "aga.chip="). The original also took any word that was
   the START of a token: a lone "aga" switched on aga.nommu, aga.chip=1,
   aga.enter_stop=0 and everything else beginning with "aga" - chip RAM
   behind the slow abort handler, 1 MB of it, Turrican 2 unplayable. */
const char * find_token(const char * string, const char * token)
{
    if (!string || !token || !*token) return NULL;
    int tl = 0;
    while (token[tl]) tl++;
    const int prefix = token[tl - 1] == '=';
    while (*string) {
        while (*string == ' ' || *string == '\t' || *string == '\n' || *string == '\r') string++;
        if (!*string) break;
        const char *w = string;
        int wl = 0;
        while (w[wl] && w[wl] != ' ' && w[wl] != '\t' && w[wl] != '\n' && w[wl] != '\r') wl++;
        if (wl >= tl) {
            int i = 0;
            while (i < tl && w[i] == token[i]) i++;
            if (i == tl && (prefix || wl == tl)) return w;
        }
        string = w + wl;
    }
    return NULL;
}
