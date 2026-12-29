# Crunchyroll Android TV APK — screens, transitions, API

Source: `H:\ClaudeData\crunchyroll-apk\com.crunchyroll.crunchyroid\base.apk` (8 dex files, ~262k strings extracted to
`scratch\dexstrings\`). Evidence = a class/descriptor name or a literal string in the string pool. Inferences are marked
**inferred**. The classes4 pool is alphabetized, so endpoint strings lost their class adjacency; base+fragment pairing
below is partly from service/repository method names.

**What the APK is** (evidence): package `com.crunchyroll.crunchyroid`; the TV build — `https://static.crunchyroll.com/i18n/cr-android-tv-app`,
`com/crunchyroll/tv/designsystem/...` (font `LatoKt`, `SlantedBoxStyle`), `ANDROID_TV_DEVICE_TYPE`, androidx leanback,
`android.software.leanback`. Compose UI (androidx.navigation `NavHost`, `MainNavGraph.kt`). API host: `beta-api.crunchyroll.com`
(our `Api.h` `Base`; dex shows `beta-api.etp-proto0.com` staging twin).

## 1. Screens

| Screen | Evidence (classes / strings) | Notes |
|---|---|---|
| Splash | `com/crunchyroll/crunchyroid/splash/ui/SplashActivity` | cold start |
| Startup / onboarding | `crunchyroid/startup/ui/StartupActivity`, `startup/ui/navigation/StartupNavDestinations`, `StartupNavGraphKt` (17 entries) | **inferred**: onboarding + user-migration entry |
| Main shell | `crunchyroid/main/ui/MainActivity`, `MainNavGraph.kt`, `MainNavDrawer.kt`, `MainDrawerItem`, drawer design package `.../components/bebop/` (`BebopMainNavDrawerViewKt`, `BebopProfileSwitcherNavDrawerItemViewKt`) | Compose NavHost inside MainActivity |
| Drawer items | `MainDrawerItem$Home/Browse/Search/Watchlist/History/Settings/Account/ProfileSwitcher/Promotion` | copy strings `HOME`, `BROWSE`, `SEARCH`, `WATCHLIST`/`WatchList`, `HISTORY`, `SETTINGS`, `Account`, `Log Out` |
| Home | `navigation/screens/HomeScreenUI`, `home/presentation/` (viewmodels `HomeFeedViewModel`, `HeroPanelViewModel`, `FeaturedPanelViewModel`, `ShowCarouselViewModel`, `WatchlistCarouselViewModel`, `UpsellViewModel`, `HomeFeedModalMatureViewModel`; components `ContinueWatchingSectionKt`, `FeaturedSectionKt`, `HeroSectionKt`, `UpsellSectionKt`, `WatchlistSectionKt`) | rows = collections of panels |
| Browse | `screens/BrowseScreenUI`, `browse/presentation/`, `api/repository/browse/BrowseRepositoryImpl` (`browseCatalog`, `getBrowseIndex`), models `browse/BrowseIndex`, `Category`, `CategoryContainer` | categories → catalog |
| Search | `screens/SearchScreenUI`, `search/presentation/`, models `search/SearchItem`, `SearchItemsContainer` | suggest via `search/search_suggest_query` |
| Show details | `showdetails/ui/ShowDetailsActivity`, `screens/ShowDetailsUI`, `showdetails/presentation/` (`ShowInfoHeroViewModel`, `ShowInfoDetailsViewModel`, `ShowInfoSimilarViewModel`, `ShowInfoViewModel`); tabs via analytics `ShowDetailsHeroViewed`, `ShowDetailsDetailsTabViewed`, `ShowDetailsSimilarTabViewed`, `ShowDetailsVideosTabViewed` | Hero + Details + Similar + Videos |
| Player | `crunchyroid/player/ui/PlayerActivity`, `screens/PlayerScreenUI`, `player/presentation/`, `player/queue/` (`QueueComponent`, `QueueItemsSource`, `QueuePlaybackController`), `player/upsell/`, media3/exoplayer + Widevine (`com/crunchyroll/core/drm/`) | route `player/{content}` |
| End slate | `endslate/presentation/` | post-playback card (**inferred**: next-up end card) |
| Watchlist | `screens/WatchlistScreenUI`, `watchlist/presentation/`, models `watchlist/WatchlistItem`, `WatchPanelsContainer` | |
| History | `screens/HistoryScreenUI`, `history/presentation/`, `api/models/history/History` | "recently watched" |
| Profile / lupin | `screens/LupinScreenUI`, route **`//lupin_switcher`**, `lupin/presentation/components/` (`AddNewLupinSwitcherCard`, `AddNewUserLupin`, `AddNewYuzu`, `LupinAvatarSelection(Item)`, `LupinAssetListOverlay`, `LupinAvatarImageOverlay`, `EditLupinButton`, `ConfirmationButton`, `LogoutConfirmationPromptContent`), `lupin/domain/` (`LupinInteractor`, `AssetInteractor`), `core/lupin/` (`LupinPreferenceManager(Impl)` remembers the last pick, `state/LupinListState`, `LupinList`, `LupinStatus`, `DeleteLupinState`, `model/ProfileType`), `api/models/user/` (`Profile`, `LupinContainer`, `CreateLupinBody`, `CreateLupinResult`, `UpdateLupinBody/AvatarBody/WallpaperBody/DisplayBody/TeenProfileBody`), `profilepins/` (`profile_pin_prompt`), teen gate (`ProfileVerificationService` `verifyPassword`/`verifyPin` + `CredentialType`, `IsTeenProfileUseCase`, `TeenProfilesConfig`), `BypassLupinList` config, `MultipleProfiles` error, `LupinIdInterceptor` + `SegmentLupinAttribute` (analytics tag every event with the lupin id) | **the profile picker**: a list of profiles + an Add New card; pick, create, edit (avatar/wallpaper/display/teen), delete, log out from it |
| Settings | `screens/SettingsScreenUI`, `settings/presentation/`, route `settings?settings_start_destination={settings_start_destination}` | |
| Language preferences | `screens/LanguagePreferencesUI`, `languagepreferences/presentation/`, route `languagepreferences/{content}?` | audio/subtitle/UI language |
| Language availability | `screens/LanguageAvailabilityUI`, `language_availability/{content}` route, `languages/LocalizedLanguage` | "this title lacks your audio language" |
| Content upsell / access gate | `screens/ContentUpsellUI` (route `content_upsell/{content}?audioLanguageUpdated=...`), `screens/ContentAccessGateUI` (route `content_access_gate/{content}?accessGateType=...`) | subscription gates before play |
| Upsell / soft registration | `upsell/UpsellType`, route `upsell/{is_new_user}?is_account_created=...`, `soft_registration/{focusIndex}` (`SOFT_REGISTRATION` analytics), `billing_success/{is_new_user}?` | plan chooser + sign-up |
| Household gating | `screens/HouseholdGatingUI`, `householdgating/presentation/`, `HouseholdGatingDebugActivity`, `household_gating_flag` | |
| Age verification | `ageverification/presentation/` (+ `ageverification/tv/`), routes `age-verify`, `age-verify-strict`, `verify-age-modal`, `/age-verification/v1/session`, `/age-assurance/v1/` | |
| Ratings modal | `ratings/presentation/`, `content-reviews/v2/rating` | |
| Consent / ToS | `consent/presentation/`, `priceconsent/presentation/`, `tos/presentation/` (+ `tos/route/`), `accounts/v1/consent`, `/tos`, `cr-mem-consent-management/v1/consents` | |
| User migration | `usermigration/presentation/`, route `usermigration/{is_user_migration_cta}`, `watch_data_migration_state` | "fun migration" from old account |
| Quick-access promo | `screens/QuickAccessPromoScreenUI`, `promotions/presentation/`, `promotions/PromotionCard` | promo slot in drawer |
| Live stream | `livestream/presentation/` (+ `livestream/tv/`), `live`, `liveStart/liveEnd` | simulcast |
| Error screens | routes `error/{error_id}?show_exit_dialog=...&error_code=...`, `error_with_menu/...`; `api/errors/ErrorType`, `ApiError` | |

## 2. Transitions

Route strings (evidence) and drawer/home analytics give the graph. `openPlayer`, `openShowDetails`, `openDrawerAction`,
`openMainDrawer`, `openError`, `ExitToMain(startDestination=...)`, `MainActivityStartDestination` are method/enum strings.

```
Splash -> Startup/Onboarding -> Main(MainActivity)
Main drawer: Home | Browse | Search | Watchlist | History | Settings | Account | ProfileSwitcher | Promotion
Home --panel/row tap--> ShowDetails  ("showdetails/{showid}?type={type}"; openShowDetails)
Home --continue-watching / up-next--> Player  ("player/{content}"; home_continue_watching_selected, watch_next_card_selected, up_next_displayed)
Home --watchlist carousel--> Watchlist (watchlist_item_selected)
ShowDetails --video/episode play--> Player (player/{content}); Details/Similar/Videos tabs inside
Browse --category--> Browse catalog (browseCatalog); --item--> ShowDetails (browse_panel_selected, history_browse_selected)
Search --result--> ShowDetails (search_result_selected); --suggest--> search_suggest_query
Watchlist/History --item--> Player or ShowDetails (watchlist_item_selected, history_item_selected)
Player --end--> EndSlate -> next up-next or back (video_up_next_displayed, ExitToMain)
Any screen --gate--> ContentAccessGate / ContentUpsell / Upsell / SoftRegistration -> billing_success
Any --mature--> HomeFeedModalMature / ratings modal; --age--> AgeVerification (age-verify)
Settings --language--> LanguagePreferences / LanguageAvailability; --profile--> LupinScreen (lupin/{lupin_id})
Settings --account--> Account (create/login: auth device flow) ; --migration--> UserMigration
Player --error--> Error / ErrorWithMenu (openError)
Sign-in / activation --picker--> lupin switcher ("//lupin_switcher": profile list + AddNewLupinSwitcherCard)
  --pick--> the token carries profile_id --> Main (BypassLupinList config skips the picker)
Drawer --ProfileSwitcher--> lupin switcher; switcher --Edit--> lupin/{lupin_id} (UpdateLupin* bodies);
  --teen--> ProfileVerificationService (password or pin); --pin--> profile_pin_prompt; --logout--> confirmation
```

Evidence vs inference: the route strings, drawer item enums and analytics "selected" events are **evidence**; which exact
screen a tap lands on (e.g. watchlist item → Player vs ShowDetails) is **inferred** from the analytics events only.

## 3. Requests and responses per screen

Host `beta-api.crunchyroll.com` unless noted. "Base+fragment" = strings exist separately; the joined path is **inferred**
from the service method names. Methods (GET/POST/PUT/DELETE) are inferred from method names (getX/addX/updateX/deleteX).

### Auth / login / profile
| Endpoint (evidence) | Method | Params / body | Response model | Key fields (evidence) |
|---|---|---|---|---|
| `auth/v1/device/code` | POST | `client_id`, `client_secret`, `scope` | `deviceauth/DeviceCodeResponse` | `device_code`, `user_code`, `qrlink`, `expires_in`, `interval` |
| `auth/v1/device/token` | POST | `grant_type` (device_code/refresh_token), `client_id`, `client_secret`, `scope` | `deviceauth/DeviceTokenResponse`, `RefreshTokenResponse`, `auth/BaseToken`, `UserTokenResponse` | `access_token`, `refresh_token`, `token_type`, `expires_in` |
| `auth/v1/token` | POST | `grant_type=client_id` (anonymous) / password / refresh | `auth/AnonymousTokenResponse`, `UserTokenResponse` | same as above; `anonymous_id` |
| `auth/v1/revoke` | POST | refresh token | `auth/LogoutResponse` | `logout_code` |
| `accounts/v1/me` | GET | — | `user/Profile` | `account_id`, `display_name`, `profile_type`, `is_mature`, `maturity_rating(s)`, `do_not_sell`, `fun_user`, `lupin_id` |
| `accounts/v1/me/profile` | GET/PUT | — | `user/Profile` | `profile_id`, `profile_name`, `avatar`, `wallpaper`, `teen-profile` |
| `accounts/v1/{account_uuid}/devices/active` | GET | — | `services/account/models/UserDevice(sResponseApiModel)` | `device_id`, `device_name`, `device_type`, `last_active` |
| `accounts/v1/consent`, `cr-mem-consent-management/v1/consents` | GET/POST | — | `consent/Consent` | `consents`, `ageConsent`, `price_change_consent_flag` |
| `accounts/v1/password_forgot`, `/tos` | POST | `email` / terms | `account/ForgotPasswordBody`, `TermsOfServiceBody` | `termsOfService`, `accepted` |
| `third-party-oauth/v1/amazon/auto_link/auth_code` | POST | — | `auth/thirdpartyoauth/AccessCodeApiModel` | `auth_code` |
| lupin endpoints (**inferred**: `lupins`, base+fragment) | GET/POST/PUT/DELETE | — | `user/CreateLupinBody`, `UpdateLupinBody`, `core/lupin/Profile` | `lupin_id`, `profile_id`, `refresh_token_profile_id`, `user_profile_access` |

### Home
| Endpoint | Method | Params | Response model | Key fields |
|---|---|---|---|---|
| `content/v2/discover/{account_uuid}/home_feed` (**inferred** join of `content/v2/discover` + `/home_feed`; our player calls exactly this) | GET | `n`, `offset`? | `homefeed/HomeFeedContainer`, `HomeFeedItemsContainer`, `HomeFeedItem`; `foxhound/FoxhoundFeed`, `FeedLayout(Item)` | `id`, `slug`, `title`, `slug_title`, `title_logo`, `images`, `images_localized`, `type`/`resource_type`, `episode_number`, `season_number`, `duration_ms`, `premium_only`, `links`, `meta`, `item_count`, `next_page`, `prev_page` |
| `/f/v1/home` (Foxhound feed; `FoxhoundRepositoryImpl getFeed`) | GET | — | `foxhound/FeedLayout(Item)` | `feed`, `feed_id`, `feed_position`, `hero`, `featured_content_id` |
| playheads: `content/v2/{account_uuid}/playheads` (+ `/batch`) | GET/PUT | body `{content_id, playhead}` | `playhead/PlayheadApiModel`, `PlayheadBatchApiModel/Body`, `UpdatePlayhead` | `playhead`, `playhead_time`, `position`, `duration_ms`, `content_id` |
| continue watching / up next: `/up_next_account`, `recommendations/v1/next` (**inferred** joins) | GET | — | `homefeed/HomeFeedItem`, `recommendation/RecommendationApiModel`, `RecommendationItem` | `up_next`, `continue_watching`, `recent_episodes`, `new_content`, `recommendation_reason`, `reasons` |

### Browse
| Endpoint | Method | Response model | Key fields |
|---|---|---|---|
| `/browse/index` (`BrowseServiceImpl getBrowseIndex`) | GET | `browse/BrowseIndex(Container)`, `api/models/auth/Index`, `ApiIndex` | `index`, `categoryCatalogs`, `menuCategoryItems` |
| `/browse`, `/categories` (`browseCatalog`, `getTenantCategories`) | GET | `browse/Category(Container)`, `CategoryImage`, `Localization`, `Background` | `category`, `categories`, `categoryItems`, `categoryTitle`, `title`, `images` |
| CMS index: `/content/v2/cms`, `cms/v2`, `index/v2` (`CmsServiceImpl getIndexForCMS`, `IndexServiceImpl getIndex`) | GET | `cms/models/Index*`, `cms/models/*` | `index`, `layout`, `modules`, `pages`, `objects` |

### Search
| Endpoint | Method | Params | Response model |
|---|---|---|---|
| `/discover/search` (joined to `content/v2`; our player uses `content/v2/discover/search?q=&n=`) | GET | `q`, `n` | `search/SearchItemsContainer`, `SearchItem` |
| `search/search_suggest_query` (+ `/*`) | GET | query | suggestions (**inferred** shape) |

### Show details
| Endpoint | Method | Response model | Key fields |
|---|---|---|---|
| panels (**inferred**: `content/v2/panels/{id}`; `PanelService getPanels/getUserPanels`) | GET | `common/Panel(sContainer)`, `PanelLinks`, `PanelMetadata`, `EpisodeMetadata`, `SeriesMetadata`, `MovieMetadata`, `MovieListingMetadata`, `PlayableAssetPanelMetadata` | `panel`, `panels`, `item`, `episode_*`, `season_*`, `series_*`, `movie_*`, `availability_*`, `maturity_rating`, `content_rating` |
| similar: `content/v2/discover/similar_to` (`PanelService getSimilar`, `SeriesRepository getSimilar`) | GET | `similar/SimilarApiModel`, `SimilarContainerApiModel` | `similar_to`, panels |
| episodes/seasons/movies/series (**inferred** joins `content/v2` + `{resource}/{id}`; services Episode/Season/Movie/Series/Video + containers) | GET | `content/Episode(Container)`, `Season(Container)`, `Movie(Container)`, `Series(Container)`, `episode/EpisodeApiModel`, `season/SeasonApiModel`, `movie/MovieApiModel`, `MovieListing`, `series/SeriesApiModel`, `video/VideoApiModel`, `VideoContainerApiModel` | `episode_number`, `episode_display_number`, `episode_title`, `episode_air_date`, `episode_count`, `season_number`, `season_display_number`, `season_title`, `season_count`, `season_guid`, `series_id`, `series_title`, `movie_title`, `movie_listing_id`, `video_guid`, `duration_ms` |
| ratings: `content-reviews/v2`, `content-reviews/v2/rating` (+ `/ratings` fragment) | GET | `contentreviews/models/*` | `rating`, `ratings`, `total_reviews` |
| languages: `language_availability/{content}`, `languagepreferences/{content}` (**inferred** join; `LanguageService`, `LanguagePreferencesService`) | GET | `language/ContentLanguage(s)`, `LanguageAvailability`, `LanguagePreferences` | `audio_language`, `subtitle_locales`, `audio_locale(s)`, `language_presentation`, `languages` |
| images: `images` field + `cdn-cgi/image` base | — | `common/Image(sContainer)` | `images`, `images_localized`, `title_logo` |

### Playback
| Endpoint | Method | Response model | Key fields |
|---|---|---|---|
| streams (**inferred**: `content/v2/videos/{id}/streams`; `VideoService getVideoStreams`, host `playback-api.cxproto0.com`) | GET | `video/VideoStreams(Container)`, `VideoVersions`, `Stream`, `Subtitle`, `AssetVersionApiModel`, `Asset`, `AssetGroup` | `streams`, `streams_link`, `drm_adaptive_dash`, `drm_multitrack_text_dash`, `preview_video_uri`, `preview_audio_uri`, `quality`, `version(s)`, `previous_version`, `offset_ms`, `intro`, `op`, `ed`, `skipped_segment_name`, `skip_events`, `video_token` |
| DRM: `/drm/v1/widevine?drmAuthParams=` (`DrmProxyService getDRMEndpoint`), `/license/widevine`, `/v1/license/widevine?specConform=true` (`getSecurePlayDRMEndpoint`; hosts `cr-license-proxy.{dev,prd,stg}.crunchyrollsvc.com`) | POST/GET | Widevine license challenge/response | `drmAuthParams`, `specConform` |
| secure play sessions: `playback/v2` + `/sessions/streaming` fragment (`SecurePlayService getSecurePlayToken/keepSessionAlive/setSessionActive/Inactive/deleteSession`; hosts `cr-play-service.{dev,stg}.crunchyrollsvc.com`) | POST/PUT/DELETE | `playback/PlaybackSessionRequest/Response`, `playbackSessionToken` | `session_id`, `playback_type`, `play_type`, `playback_source`, `session_heartbeat`, `keepAlive`, `country` |
| other devices: `playback/v1/sessions/streaming` (`PlaybackService getSessions`) | GET | `playback/StreamingDevicesResponseApiModel`, `StreamingDevice` | `device_id`, `device_name`, `active` |
| skip events: `skip-events/production` (host `static.crunchyroll.com`) | GET | `video/SkipEvent(s)`, `SkipEventType`, `playback/SkipEventsResponse` | `intro`, `op`, `ed`, `skipoffset`, `skipped_segment_name` |
| playheads (resume) | GET/PUT | as Home above | |

### Watchlist / history / recommendations
| Endpoint | Method | Response model |
|---|---|---|
| watchlist (**inferred** join `content/v2` + queue-ish path; `WatchlistService getWatchlist/addWatchlistItem/deleteWatchlistItem`, `WatchlistRepositoryImpl`) | GET/POST/DELETE | `watchlist/WatchlistItemsContainer`, `WatchlistItem(Body)`, `WatchPanel(sContainer)`, `WatchlistPanelsContainerMetadata`, `WatchlistStatus` |
| watch history (`WatchHistoryService getWatchHistory/markAsWatched/deleteWatchHistory`; models `watchhistory/WatchHistoryContainer`, `WatchHistoryPanel`) | GET/PUT/DELETE | `watchhistory/*`, `api/models/history/History` |
| membership history: `ledger/v1/history` | GET | `ledger/models/*`; `total_hours_watched`, `total_minutes`, `episodesWatchedLabel`, `titlesWatchedLabel` |
| recommendations: `recommendations/v1/next` | GET | `recommendation/*` |

### Subscription / upsell / account screens
| Endpoint | Method | Response model | Key fields |
|---|---|---|---|
| `subs/v2/products` (`getProducts/getProductBySku/getThirdPartyProducts`) | GET | `product/Sku`, `Product`, `ProductContainer`, `ProductData` | `sku`, `sku_title`, `default_sku`, `term`, `price`, `price_line`, `billing_period` |
| `subs/v1/subscriptions`, `subscriptions/state` (`getUserSubscriptionState`) | GET | `subscription/Subscription`, `SubscriptionState` | `state`, `status`, `active_free_trial`, `free_trial_eligible/duration/preliminary` |
| `subs/v2/3p/promotions`, `subs/v1/accounts` | GET | `promotions/PromotionContainer`, `subs/Accounts`, `Subs`, `Subscriptions`, `Skus`, `subscription/UserBenefits(Response)`, `UserBenefits`, `Promotion`, `UserRedemptionCode` | `promotions`, `promotion_status`, `promotion_type`, `offer_id/price/type`, `benefits`, `plan` |
| purchase/verify: `partners/v1/google-play/verify-purchase`, `/v1/amazon/verify-purchase` (host `vlt7a0bh0g.execute-api.us-west-2.amazonaws.com/dev`), A9 ads (`ads/AmazonA9Body/Response`; `e/c2s/ads`) | POST | `purchase/PurchaseInfo`, `Purchase`, `iap/*`, `ads/*` | `purchase_fulfilled`, `purchase_item`, `purchase_metadata`, `purchase_response`, `purchase_token`, `receipt_id/state/verification` |
| upsell: `upsell/Upsell(UpsellBody/Response/UpsellType)` (**inferred** path) | GET/POST | `upsell/*` | `upsell`, `upsellType` |
| age: `/age-verification/v1/session`, `/age-assurance/v1/` | GET/POST | `ageverification/models/AgeVerificationSessionResponse`, `AgeVerificationStatus(Response)`, `ageassurance/models/AgeAssuranceResponse`, `CrunchyrollAgeSignalPayload` | `age_assurance_flag`, `age_verification_flag`, `household_gating_flag` |
| migration: `/fun-migrator/v1/watch-data`, `/migrate/overwrite` (`UserMigrationService getMigratableShows/migrateWatchData/verifyUserMigration`) | GET/POST | `usermigration/UserMigrationRequest/Response`, `migration/MigrationData`, `MigrationStatus` | `migration_status`, `watch_data_status`, `watch_data_migration_state` |
| misc: `/universal-series-mapping/v1`, `/metal/v1` (promo), `cr-notification-pref-router-service/v1/urls`, `crunchylists/v1/lists/{me,public,report-reasons}`, `assets/v2`, `/statistic`, telemetry `api/v2/{logs,rum,spans,srcmap}` + `api/v1/validate` | GET/POST | `crunchylists/models/*`, `assets/AssetsContainer`, `arc/ArcStatisticsApiModel`, `notification/models/NotificationCenters` | `collection_id`, `collection_types`, `lists`, `items` |

Languages as static files: `config/i18n/v3/audio_languages.json`, `timed_text_languages.json`, `ui_languages.json`
(`StaticFileService`/`LanguageService`, host `static.crunchyroll.com`); UI copy bundle `/i18n/cr-android-app/` and
`/i18n/cr-android-tv-app/` (`TranslationsService`).

Other hosts seen (evidence): `beta-api.etp-proto0.com`, `playback-api.cxproto0.com`, `playback-api.cx-staging.com`,
`cr-license-proxy.{dev,prd,stg}.crunchyrollsvc.com`, `cr-play-service.{dev,stg}.crunchyrollsvc.com`,
`eec.crunchyroll.com` / `eec.stage.crunchyroll.com`, `pl.crunchyroll.com` / `pl.etp-proto0.com` / `pl.etp-staging.com`,
`static.crunchyroll.com`, `www.crunchyroll.com`, `api.segment.io/v1`.

## 4. Our player vs the app

Our player (`src/crunchyroll/Api.cpp`, `Auth.cpp`) already calls:
`POST /auth/v1/token`, `POST /auth/v1/device/code`, `POST /auth/v1/device/token`, `GET /accounts/v1/me`,
`GET /content/v2/discover/search?q=&n=`, `GET /content/v2/discover/{account}/home_feed?n=`,
`GET /content/v2/cms/seasons/{id}/episodes?n=`, `GET|PUT /content/v2/{account}/playheads`.

New endpoints the app uses, grouped by screen:

| Screen | New endpoints (evidence unless noted) |
|---|---|
| Browse | `/browse/index`, `/browse`, `/categories`; CMS `index/v2`, `/content/v2/cms`, `cms/v2` |
| Search | `search/search_suggest_query` |
| Show details | panels (**inferred** `content/v2/panels/{id}`), `content/v2/discover/similar_to`, `content-reviews/v2/rating`, `language_availability/{content}`, `languagepreferences/{content}` |
| Playback | `playback/v2` + `/sessions/streaming` (secure play), `playback/v1/sessions/streaming` (devices), `/drm/v1/widevine?drmAuthParams=`, `/v1/license/widevine?specConform=true`, streams (**inferred** `content/v2/videos/{id}/streams`), `skip-events/production`, `/up_next_account`, `recommendations/v1/next`, playheads `/batch` |
| Profile / switcher | `accounts/v1/me/profile`, lupin endpoints (**inferred**), `accounts/v1/{account_uuid}/devices/active`, `auth/v1/revoke` |
| Settings / languages | `config/i18n/v3/*.json`, `/i18n/cr-android-app/` (UI copy) |
| Watchlist / history | watchlist + watch-history endpoints (**inferred** joins), `ledger/v1/history` |
| Upsell / subscription | `subs/v2/products`, `subs/v1/subscriptions`, `subscriptions/state`, `subs/v2/3p/promotions`, `subs/v1/accounts`, benefits (**inferred**), `/tos`, `accounts/v1/consent`, `cr-mem-consent-management/v1/consents` |
| Age / household / migration | `/age-verification/v1/session`, `/age-assurance/v1/`, `/fun-migrator/v1/watch-data`, `/migrate/overwrite` |
| Home extras | `/f/v1/home` (foxhound feed) |
| Misc | `/universal-series-mapping/v1`, `/metal/v1`, `crunchylists/v1/lists/*`, `partners/v1/google-play/verify-purchase`, `/v1/amazon/verify-purchase`, `cr-notification-pref-router-service/v1/urls`, `assets/v2`, `/statistic`, telemetry `api/v2/{logs,rum,spans}` |

## 5. Three most useful facts for drawing a Browse section (TV-like player)

1. **Everything is a Panel.** The feed is a list of `Panel`s (`common/Panel(sContainer)`) with `item_type`/`resource_type`,
   `links`, `meta`, `images`/`images_localized`, `title`/`slug`/`title_logo`; rows are collections
   (`ApiCollection`, `HomeFeedItemsContainer`). Imitate the home feed as: fetch feed → for each item draw poster art from
   `images` (with `images_localized` for the user's language) + `title` + a corner badge from `links`/`meta`
   (e.g. `premium_only`, `up_next`, `continue_watching`).
2. **Show details = Hero + episode list + Similar + Videos.** Route `showdetails/{showid}?type={type}` with four sections
   (`ShowInfoHero/Details/Similar/ViewModels`); episodes come with `episode_number`/`episode_display_number`/`episode_title`
   and seasons with `season_number`/`season_display_number`/`season_title`; Similar is a separate call
   (`content/v2/discover/similar_to`). A TV browse/detail screen should show: hero art, S/E-numbered episode list,
   "more like this" row, and a play button that resumes via playheads.
3. **Playback = secure-play session + Widevine + up-next.** Start a `playback/v2` session, fetch the Widevine license via
   `drm/v1/widevine?drmAuthParams=` → `v1/license/widevine?specConform=true`, then streams with
   `drm_adaptive_dash`/`drm_multitrack_text_dash` + `offset_ms` skip segments (`intro`/`op`/`ed`); after play, an up-next
   card (`up_next`, `recommendations/v1/next`) and `ExitToMain` back to the drawer home. Drawer = the TV navigation model
   (Home/Browse/Search/Watchlist/History/Settings/Account + profile switcher), design = Lato font + slanted-box
   "bebop" drawer (`tv/designsystem`, `components/bebop/`).