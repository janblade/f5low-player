# The Crunchyroll protocol, stage by stage

What the TV app (and this player) speaks to Crunchyroll, from the app's dex and from live probes of
`beta-api.crunchyroll.com` on 2026-12-29 (token = the device flow; account `d8294da9-…`, country PH).
Screens and transitions: `apk-screens-and-api.md` (same folder). Every call below is marked:
**LIVE** = answered to this machine with the JSON shown or described; **DEX** = string-pool evidence only;
**INFERRED** = pairing/method guessed from service or repository method names.

## 0. Conventions

- Host `https://beta-api.crunchyroll.com` (dex: staging twin `beta-api.etp-proto0.com`; playback hosts
  `cr-play-service.{dev,stg}.crunchyrollsvc.com`, `cr-license-proxy.{dev,stg,prd}.crunchyrollsvc.com`,
  `playback-api.cxproto0.com`).
- Auth: `Authorization: Bearer <access_token>` from `auth/v1/device/token`; `/auth/v1/*` calls carry HTTP basic
  of the client id:secret. Renewal: `POST auth/v1/token` `grant_type=refresh_token` + the client's device fields.
- Pagination: `n` (and `offset` on feeds). Answers carry `total`; the feed tail is `"meta":{},"total":16` (LIVE).
- Errors: `{"code":…,"context":[{"code":…,"field":…}],"error":…}` — e.g. `authorization_pending` while a device
  code waits, `invalid_request` + `missing_required_field` for a missing field (both LIVE).
- Three statuses from this machine: **401** = the token died; **502** = a service down from here (`/browse`,
  profiles, recommendations, language availability); **404** = a path or host wrong for this machine
  (panels, similar_to, streams, rating, episodes-by-series). A 502/404 is not proof the app's path is wrong.
- Field names are the kotlinx-serializer names in the dex string pool (snake_case).

## 1. The stages (the app's screens, in the order a user moves)

```
sign in (device code -> activation page -> token) -> me
   -> Home feed (hero, rows, continue watching)      -> play (resume via playhead)
   -> Browse (categories -> catalog)                 -> show details (hero, episodes, similar, videos)
   -> Search (results + suggest)                     -> play
   -> Watchlist / History                            -> play or details
   -> gates (upsell, age, household, mature)         -> back to the stage above
   -> settings, profile switcher, languages          (side stages)
```

## 2. Sign in and who I am

**LIVE** `POST /auth/v1/device/code` — body `client_id, scope, device_name, device_type, device_id`
→ `{user_code, device_code, interval, expires_in}` (verification page opened by the player in the browser).
**LIVE** `POST /auth/v1/device/token` — body `device_code, grant_type=device_code, client_id`
→ `{access_token, refresh_token, expires_in, token_type, scope, country, account_id, profile_id}`;
`authorization_pending` (400) while the page waits. **DEX** `POST /auth/v1/token` (refresh, anonymous,
password), `POST /auth/v1/revoke`.
**LIVE** `GET /accounts/v1/me` → `{account_id, external_id, email, phone, email_verified, has_password,
created}` — no `id`, no display name any more; the player falls back to `account_id` and to the email for a
name. **DEX** `GET/PUT /accounts/v1/me/profile` (`profile_id, profile_name, avatar, wallpaper,
teen-profile`), `GET /accounts/v1/{account_uuid}/devices/active`, consent and ToS calls, lupin endpoints.

**Profile selection (the picker).** DEX: the switcher screen (`//lupin_switcher`) lists the account's profiles
beside an Add New card, and picking one is what puts `profile_id` on the token. The list comes from the lupin
service (`LupinService`, `LupinRepository`; no path literal in the pool, so `lupins…` is INFERRED) →
`LupinContainer` of `user/Profile`: `lupin_id, profile_id, profile_name, profile_type, avatar, wallpaper,
is_mature, maturity_rating, user_profile_access, display_name`. Create = `CreateLupinBody` → `CreateLupinResult`;
edit = `UpdateLupinBody` / `AvatarBody` / `WallpaperBody` / `DisplayBody` / `TeenProfileBody`; delete likewise;
a teen profile verifies with `ProfileVerificationRequestBody` (`CredentialType`: password or pin). The
remembered pick lives in `LupinPreferenceManager`; the `BypassLupinList` config skips the picker; a
`MultipleProfiles` error means no profile was chosen. `refresh_token_profile_id` ties a refresh token back to
the profile that issued it, and `LupinIdInterceptor` tags analytics with the lupin id. LIVE here: the token's
`profile_id` equalled the account id (this account's default profile), so the picker never appeared to the
player. **For our player:** the key records account and name only; the protocol says a token is per profile —
switching profiles later means re-running the device flow per profile, or the refresh_token_profile_id route.

## 3. Home feed

**LIVE** `GET /content/v2/discover/{account}/home_feed?n=` →

```json
{"data":[{"id":"hero_carousel-117282","title":"…","resource_type":"hero_carousel","display_type":"hero",
  "items":[{"id":100055,"images":{"landscape_poster":"…png","portrait_poster":"…png"},
  "link":"https://www.crunchyroll.com/watch/…"}], …}],"meta":{},"total":16}
```

A feed item is a **Panel collection**: `id, title, resource_type, display_type, items[]` where each item carries
`images` (named poster variants), `link`, `meta`. **DEX** `/f/v1/home` (Foxhound feed), `/up_next_account`,
`recommendations/v1/next` (502 from here). **LIVE** playheads `GET|PUT /content/v2/{account}/playheads`
(the player's resume).

A shelf mostly carries no shows itself but where to ask for them. **LIVE via the player**: `link` (a path under
`/content/v2/`, followed only if it is one), `panel` (one show), `ids` (asked for with
`GET /content/v2/cms/objects/{id,id,…}`), and `response_type` for what comes back. Posters are PNG; the player asks
`imgsrv.crunchyroll.com/cdn-cgi/image/format=jpeg,…/catalog/crunchyroll/<name>.png` for a JPEG of the size it draws.

## 4. Browse

**LIVE via the player** `GET /content/v2/discover/categories` and `GET /content/v2/discover/browse?type=series&
sort_by=popularity|newly_added|alphabetical&n=&start=&categories=` → `total` and `data[]` of series panels.

**DEX** `GET /browse/index` → `BrowseIndex(Container)` (`index, categoryCatalogs, menuCategoryItems`);
`GET /browse` + `/categories` → `Category(Container)` (`categories, categoryItems, categoryTitle, title,
images`, `CategoryImage`, `Background`). **LIVE**: these three answer 502 from this machine, so their shapes
stay dex-only; the two above do the same work.

## 5. Search

**LIVE via the player** `GET /content/v2/discover/search?q=&n=` → `SearchItemsContainer` / `SearchItem`.
**DEX** `search/search_suggest_query` (suggest).

## 6. Show details

**LIVE (field list)** — a history/watchlist record's panel carries the whole detail vocabulary:
`id, external_id, type, slug_title, title, description, images{thumbnail[[{width,height,source}…]]},
streams_link, episode_metadata{audio_locale, duration_ms, episode, episode_air_date, episode_number,
season_number, season_display_number, season_title, season_id, series_id, series_title, subtitle_locales,
maturity_ratings, is_premium_only, is_mature, is_dubbed, is_subbed, language_presentation, versions,
availability_starts/ends/status, content_descriptors, roles, upload_date}`.
**LIVE** the click-a-title pair, pinned 2026-12-29: `GET /content/v2/cms/series/{series_id}` (hero + about) and
`GET /content/v2/cms/seasons/{season_id}/episodes?n=` (the episode list; the season id comes from the panel's
`episode_metadata.season_id`). Full JSON in `crunchyroll-ui-paths.md` §6.
**DEX** panels by id (**path unresolved**: `content/v2/panels/{id}` and `content/v2/discover/panels/{id}` both
404 here), `content/v2/discover/similar_to` (404 here with `?id=`), `content-reviews/v2/rating` (404 here),
`language_availability/{content}` (502 here), episodes/seasons under `content/v2/cms/…` (the player already
calls `content/v2/cms/seasons/{id}/episodes`).

## 7. Playback

**DEX** secure play: `playback/v2` + `/sessions/streaming` (POST/PUT/DELETE: token, keep-alive, active,
inactive, delete) → `session_id, playback_type, session_heartbeat, keepAlive, country`; other devices
`playback/v1/sessions/streaming`. DRM: `GET /drm/v1/widevine?drmAuthParams=` then the license at
`v1/license/widevine?specConform=true` on the license-proxy hosts. Streams: the panel's own
`streams_link` = `/content/v2/cms/videos/{video}/streams` → `VideoStreams(Container)` (`streams,
drm_adaptive_dash, drm_multitrack_text_dash, quality, versions, preview_video_uri`); **LIVE**: that link
404s on beta-api, so streams live behind another host (dex: `playback-api.cxproto0.com` staging).
Skip events: `skip-events/production` on `static.crunchyroll.com` (`intro, op, ed, offset_ms`).
Up next: `up_next`, `recommendations/v1/next` (502 here). **LIVE** playheads PUT = the resume write.

## 8. What a screen is drawn from

Everything on screen is a **Panel**: poster art from `images` / `images_localized` (thumbnail arrays with
width/height/source), `title` / `slug_title`, corner badges from `meta` / `links` (`premium_only`,
`up_next`, `continue_watching`, `watchlist`), `type` / `resource_type` for the shape. A tile = image + title +
badge; a row = a panel collection; a feed = rows. Details = hero + S/E episode list (`episode_number`,
`season_display_number`, `episode_title`, `episode_air_date`) + similar row + play that resumes from the
playhead. Playback = session + Widevine + DASH with intro/op/ed skips, then up-next back to home.

## 9. The player against this protocol

| Stage | Player calls today | Missing for the app's screens |
|---|---|---|
| Sign in | device/code, device/token, me, token refresh | revoke, me/profile, lupin, devices/active |
| Home | home_feed and its shelves, cms/objects | foxhound feed, up_next, recommendations |
| Browse | discover/categories, discover/browse | — |
| Search | discover/search | suggest |
| Details | cms seasons/episodes | panels, similar_to, rating, languages |
| Playback | — (widevine DASH pending CDM gate) | sessions, streams, skip events, up next |
| Watchlist/history | watchlist, history | add / remove, ledger |
| Gates/settings | — | subs, age, consent, migration, i18n static files |