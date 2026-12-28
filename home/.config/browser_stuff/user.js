// Linked into the LibreWolf profile by setup.sh; lets the profile load chrome/userChrome.css and chrome/userContent.css
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);
// restore previous session (keeps Sidebery panels/tabs)
user_pref("browser.startup.page", 3);
