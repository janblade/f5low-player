# Every UI path, and the request and response at each

The ledger: what the program does on every path a user can take, and the request and response of each call.
Conventions, screens and transitions: `apk-screens-and-api.md`; the stage view: `crunchyroll-protocol.md`.
Marks: **LIVE** = answered to this machine on 2026-12-29 (JSON shown); **DEX** = string-pool evidence only;
**INFERRED** = pairing or method guessed from method names. Host `beta-api.crunchyroll.com` unless said.
Auth: `Authorization: Bearer <access_token>`; the token lives **300 s** (LIVE) and is renewed by
`POST /auth/v1/token` (`grant_type=refresh_token` + the client's device fields) — the player's `Renew`.

## 1. Cold start, sign in

**Path:** player asks for a code → browser opens the activation page → user signs in and presses Activate →
the player trades the code.
**Request:** `POST /auth/v1/device/code` (basic client) → LIVE `{user_code, device_code, interval, expires_in}`;
`POST /auth/v1/device/token` `{device_code, grant_type=device_code, client_id}` → LIVE
`{access_token, refresh_token, expires_in, token_type, scope, country, account_id, profile_id}`;
`authorization_pending` (400) while the page waits.
**Response kept:** the key file (account, name, refresh, client).

## 2. Who am I

**Request:** `GET /accounts/v1/me` → LIVE `{account_id, external_id, email, phone, email_verified,
has_password, created}` — no `id`, no display name; the player falls back to `account_id`, email as the name.
**Renewal:** `POST /auth/v1/token` → LIVE a fresh `{access_token, refresh_token, …}` (300 s).

## 3. Profile selection (the picker)

**Path:** activation or the drawer's ProfileSwitcher → the lupin switcher (`//lupin_switcher`): the profile
list beside an Add New card; picking puts `profile_id` on the token. **DEX** (502/absent here):
`LupinService` list → `LupinContainer` of `user/Profile` (`lupin_id, profile_id, profile_name, profile_type,
avatar, wallpaper, is_mature, maturity_rating, user_profile_access, display_name`); create/update/delete bodies;
teen verification (`CredentialType` password|pin); `BypassLupinList` skips the picker; this account's default
profile equals its account id, so the picker never appeared to the player.

## 4. Home feed

**Request:** `GET /content/v2/discover/{account}/home_feed?n=` → LIVE, e.g.
```json
{"data":[{"id":"hero_carousel-117282","title":"…","resource_type":"hero_carousel","display_type":"hero",
  "items":[{"id":100055,"images":{"landscape_poster":"…png","portrait_poster":"…png"},
  "link":"https://www.crunchyroll.com/watch/…"}]}],"meta":{},"total":16}
```
Rows are panel collections; each item carries `images` + `link` + `meta`. **DEX:** `/f/v1/home`,
`/up_next_account`, `recommendations/v1/next` (502 here).

## 5. Resume (continue watching)

**Request:** `GET|PUT /content/v2/{account}/playheads` (the player's) → `playhead, playhead_time, position,
duration_ms, content_id`; **LIVE** in history: a record's `playhead, fully_watched, new`.

## 6. Click a title (the show-details screen)

**Path:** a panel tap on home / browse / search / watchlist opens Show details.
**Request 1 (hero + about):** `GET /content/v2/cms/series/{series_id}` → LIVE:
```json
{"total":1,"data":[{"id":"GT00384004","channel_id":"crunchyroll","title":"Overgeared","slug_title":"overgeared",
 "description":"Escape everyday life in SATISFY, …","extended_description":"","keywords":["fall-2026"],
 "season_tag…":…}]}
```
**Request 2 (the episode list):** `GET /content/v2/cms/seasons/{season_id}/episodes?n=` → LIVE (77 kB):
```json
{"data":[{"id":"GE00384228ENUS","channel_id":"crunchyroll","series_id":"GT00384004","series_title":"Overgeared",
 "series_slug_title":"overgeared","season_id":"GS00384033ENUS","season_title":"Season 1",
 "season_slug_title":"season-1","season_number":1,"episode":"1","episode_number":1,"sequence_number":1,
 "season_display_number":"","season_sequence_number":1,"production_episode_id":"","title":"Legendary Class",
 "slug_title":"legendary-class","description":"Grid hopes to strike it rich in the VR game Satisfy. …"}]}
```
The `season_id` comes from the panel's `episode_metadata.season_id` (LIVE field list) or the series object.
**DEX:** the similar row (`content/v2/discover/similar_to`, 404 here), ratings (`content-reviews/v2/rating`,
404 here), languages (`language_availability/{content}`, 502 here).

## 7. Play an episode

**DEX:** streams at the panel's own `streams_link` = `/content/v2/cms/videos/{video}/streams` →
`VideoStreams(Container)` (`streams, drm_adaptive_dash, drm_multitrack_text_dash, quality, versions,
preview_video_uri`); 404 on beta-api and `playback-api.crunchyroll.com` does not resolve, so the streams host
stays unknown from here (dex: `playback-api.cxproto0.com` staging). Widevine: `GET /drm/v1/widevine?drmAuthParams=`
then the license on `cr-license-proxy.{prd}.crunchyrollsvc.com`. Session: `playback/v2` + `/sessions/streaming`
(POST/PUT/DELETE: token, keep-alive, active, inactive, delete) → `session_id, playback_type, session_heartbeat,
keepAlive, country` (403 html here). Skip events: `skip-events/production` on `static.crunchyroll.com`
(`intro, op, ed, offset_ms`). **LIVE:** the playhead PUT on stop (§5).

## 8. After playback

**DEX:** the up-next card (`up_next`, `recommendations/v1/next` — 502 here), then `ExitToMain` back to home.

## 9. Browse

**Path:** drawer → Browse → a category → its catalog → a panel → Show details (§6).
**Requests:** `GET /content/v2/discover/categories`, then `GET /content/v2/discover/browse?type=series&sort_by=&n=&start=&categories=`
(the player's, LIVE). **DEX:** `GET /browse/index` → `BrowseIndex(Container)` (`index, categoryCatalogs, menuCategoryItems`);
`GET /browse` + `/categories` → `Category(Container)` (`categories, categoryItems, categoryTitle, title,
images`). These three answer 502 from this machine, so their shapes stay dex-only.

## 10. Search

**Request:** `GET /content/v2/discover/search?q=&n=` (the player's, LIVE) → `SearchItemsContainer` /
`SearchItem`; **DEX** suggest: `search/search_suggest_query`.

## 11. Watchlist and history

**Requests:** `GET /content/v2/discover/{account}/watchlist` → LIVE `{"total":26,"data":[{"panel":{…episode
panel…}}]}`; `GET /content/v2/discover/{account}/history` → LIVE `{"total":37,"data":[{"playhead":0,
"fully_watched":false,"new":false,"panel":{…}}]}`; `GET /ledger/v1/history` → LIVE
`{"accountId":"…","records":[]}`. **DEX:** add/delete watchlist item, mark-as-watched.

## 12. Gates, settings, sides

**DEX:** upsell and access gates (`subs/v2/products`, `subscriptions/state`), age (`/age-verification/v1/session`),
household, mature modal, consent/ToS (`accounts/v1/consent`, `/tos`), migration (`/fun-migrator/v1/watch-data`),
languages (static `config/i18n/v3/*.json`), devices (`accounts/v1/{uuid}/devices/active`), profile pins,
teens. None answered from this machine yet.

## 13. Errors on every path

**LIVE:** 401 `{"code":"content.error.invalid_auth_token"}` = the 300 s token died (renew, §2);
400 `{"code":…,"context":[{"code":…,"field":…}],"error":…}` (`authorization_pending`,
`missing_required_field`); 502 = a service down from this machine (`/browse`, profiles, recommendations,
languages); 404 = a path or host wrong for this machine (streams, panels, similar, rating).