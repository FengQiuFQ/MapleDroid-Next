// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"errors"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"strings"

	"github.com/blacktop/go-plist"
)

// Bump whenever launchdDisabledLabels, launchdDisabledAppExtensions, or
// launchdCoreKeepLabels changes so existing roots automatically re-prune from
// launchd.plist.orig on the next `fwprep data`.
const launchdPruneVersion = "p1-2-v25-next-alerts\n"

// These prepared roots supported independent maintenance before the alert
// policy changed. They are not firmware originals and still need a re-prune.
func legacyLaunchdStamp(stamp []byte) bool {
	return string(stamp) == "p1-2-v23\n" || string(stamp) == "p1-2-v24\n" || string(stamp) == "p1-2-v25\n"
}

// Daemons disabled in /private/var/db/com.apple.xpc.launchd/disabled.plist and removed
// from /System/Library/xpc/launchd.plist. Covers hardware drivers absent on Android,
// Apple Watch/Vision companion services, always-crashing daemons, background telemetry /
// proactive / Duet schedulers, and non-essential system services (Siri/AI,
// cellular/telephony, iCloud/Apple ID/Store/Wallet, Find My/Health, Screen Time/MDM,
// Continuity/AirDrop, widgets/Spotlight) that no foreground iOS app depends on.
//
// Daemons whose live clients retry-loop on bootstrap_look_up or break Home Screen boot
// (bluetoothd, wifid, WirelessRadioManager, PerfPowerServices, seld, aonsensed,
// biometrickitd.pearl, mobileactivationd, manageddeviced, sleepd) are intentionally NOT here.
var launchdDisabledLabels = []string{
	// lskdd exits without its hardware support and blocks ordinary HLS clients.
	"com.apple.lskdd",
	// IOWatchdog, NVMe panic dump, CoreDevice TCP pairing.
	"com.apple.watchdogd",
	"com.apple.DumpPanic",
	"com.apple.dt.remotepairingdeviced",

	// Apple Watch / Vision / companion sync (includes crash-looping replicatord).
	"com.apple.nanoprefsyncd.2",
	"com.apple.wcd",
	"com.apple.pairedsyncd",
	"com.apple.bulletindistributord",
	"com.apple.brook.brookcompaniond",
	"com.apple.nanophone",
	"com.apple.magicswitchd.companion",
	"com.apple.companioninferenceserviced",
	"com.apple.replicatord",
	"com.apple.nanotimekitcompaniond",
	"com.apple.watchpresenced",
	"com.apple.visioncompaniond",

	// Hearing accessibility (Live Listen, hearing modes of AirPods and hearing devices): heard
	// talks to audioaccessoryd's com.apple.HearingModeService (cloudpaird, pruned below, which
	// without Bluetooth spins itself), reconnecting without pause while it is missing, and holds
	// launchd and itself busy and the interface stalled.
	"com.apple.accessibility.heard",

	// Hardware / firmware / accessory / UWB / NFC / camera ISP updaters absent on Android.
	"com.apple.iomfb_bics_daemon",
	"com.apple.iomfb_fdr_loader",
	"com.apple.mtmergeprops",
	"com.apple.batterytrapd",
	"com.apple.peakpowermanagerd",
	"com.apple.accessoryupdaterd",
	"com.apple.driverkitd",
	"com.apple.appleh13camerad",
	"com.apple.dietappleh13camerad",
	"com.apple.uarpassetmanagerd",
	"com.apple.uarpd",
	"com.apple.uarphidd",
	"com.apple.uarppersonalizationd",
	"com.apple.usbsmartcardreaderd",
	"com.apple.retimerd",
	"com.apple.ioupsd",
	"com.apple.wifiFirmwareLoader",
	"com.apple.corerepaird",
	"com.apple.sensorkitd",
	"com.apple.SensorKitALSHelper",
	"com.apple.facemetricsd",
	"com.apple.nearbyd",
	"com.apple.wirelessinsightsd",
	"com.apple.accessoryd",
	"com.apple.caraccessoryd",
	"com.apple.dockaccessoryd",
	"com.apple.nfcd",

	// OTA / crash reporters / daemons that immediately brk on unsupported host features.
	"com.apple.OTACrashCopier",
	"com.apple.mobile.softwareupdated",
	"com.apple.DumpBasebandCrash",
	"com.apple.terminusd",

	// Pure telemetry, analytics, and diagnostic uploaders.
	"com.apple.osanalytics.osanalyticshelper",
	"com.apple.osanalytics.osanalyticshelper.agent",
	"com.apple.analyticsagent",
	"com.apple.audioanalyticsd",
	"com.apple.ecosystemanalyticsd",
	"com.apple.geoanalyticsd",
	"com.apple.inputanalyticsd",
	"com.apple.wifianalyticsd",
	"com.apple.cloudtelemetryd",
	"com.apple.hangtelemetryd",
	"com.apple.libsqlite3.dbtelemetryd",
	"com.apple.usbctelemetryd",
	"com.apple.rtcreportingd",
	"com.apple.diagnosticspushd",
	"com.apple.logd_reporter",
	"com.apple.signpost.signpost_reporter",
	"com.apple.systemstats.microstackshot_periodic",
	"com.apple.nand.aspcarry",
	"com.apple.proactiveeventtrackerd",
	"com.apple.Maps.geocorrectiond",
	"com.apple.ap.adprivacyd",

	// Background Duet / proactive / AI / Fitness+ schedulers that trigger boot storms.
	"com.apple.contextstored",
	"com.apple.coreduetd",
	"com.apple.suggestd",
	"com.apple.siriknowledged",
	"com.apple.modelcatalogd",
	"com.apple.modelmanagerd",
	"com.apple.visualintelligenced",
	"com.apple.spotlightknowledged",
	"com.apple.spotlightknowledged.updater",
	"com.apple.parsecd",
	"com.apple.triald",
	"com.apple.fitcore",
	"com.apple.fitcore.session",
	"com.apple.activityawardsd",
	"com.apple.activitysharingd",

	// Thread.
	"com.apple.ThreadCommissionerService",

	// Siri / Speech / AI / MicroLocation / AppIntents.
	"com.apple.sirittsd",
	"com.apple.corespeechd",
	"com.apple.ospredictiond",
	"com.apple.milod",

	// Cellular / Telephony / FaceTime / iMessage / Voicemail.
	"com.apple.CommCenter",
	"com.apple.CommCenterMobileHelper",
	"com.apple.telephonyutilities.callservicesd",
	"com.apple.callverificationd",
	"com.apple.voicemail.vmd",
	"com.apple.imagent",
	"com.apple.transparencyd",
	"com.apple.StatusKitAgent",
	"com.apple.sociallayerd",
	"com.apple.cmfsyncagent",

	// iCloud / Push / Apple ID / Store / TV / GameCenter / Wallet / Finance.
	"com.apple.backupd",
	"com.apple.ndoagent",
	"com.apple.watchlistd",
	"com.apple.videosubscriptionsd",
	"com.apple.gamed",
	"com.apple.gamepolicyd",
	"com.apple.passd",
	"com.apple.seserviced",
	"com.apple.frauddefensed",

	// Routine / Maps Push / Health.
	"com.apple.routined",
	"com.apple.Maps.mapspushd",
	"com.apple.healthd",

	// Screen Time / Family Controls / MDM / Device Configuration.
	"com.apple.ScreenTimeSettingsAgent",
	"com.apple.UsageTrackingAgent",
	"com.apple.FamilyControlsAgent",
	"com.apple.ManagedSettingsAgent",
	"com.apple.familycircled",
	"com.apple.askpermissiond",
	"com.apple.deviceconfigurationd",
	"com.apple.DeviceConfigurationAgent",
	"com.apple.appmanagedfeaturesd",

	// Continuity / CarPlay / External Accessories / OTA Assets / Telemetry / Indexers.
	"com.apple.cloudpaird",
	"com.apple.coreservices.useractivityd",
	"com.apple.carkitd",
	"com.apple.deviceaccessd",
	"com.apple.bluetoothuserd",
	"com.apple.wifip2pd",
	"com.apple.MobileInternetSharing",
	"com.apple.analyticsd",
	"com.apple.privacyaccountingd",
	"com.apple.batteryintelligenced",
	"com.apple.powerexperienced",
	"com.apple.remoted",
	"com.apple.centaurid",
	"com.apple.networkserviceproxy",
	"com.apple.symptomsd",
	"com.apple.pfd",
	"com.apple.mediaanalysisd",

	// Widgets / Spotlight / Accessibility / Background indexers.
	"com.apple.AccessibilityUIServer",
	"com.apple.accessibility.axassetsd",
	"com.apple.corespotlightservice",
	"com.apple.siriappintentsd",
	"com.apple.remoteappintentsd",
	"com.apple.contacts.postersyncd",
	"com.apple.contacts.donation-agent",
	"com.apple.assetsd.nebulad",
}

// iOS 和 iPadOS 按需启动账户相关服务，手表仍沿用原有的禁用策略。
var accountServiceLabels = []string{
	"com.apple.cloudd",
	"com.apple.apsd",
	"com.apple.appleaccountd",
	"com.apple.appleidsetupd",
	"com.apple.akd",
	"com.apple.cdpd",
	"com.apple.followupd",
	"com.apple.adid",
	"com.apple.ctkd",
	"com.apple.identityservicesd",
	"com.apple.syncdefaultsd",
	"com.apple.findmy.findmylocated",
	"com.apple.icloud.findmydeviced",
	"com.apple.icloud.searchpartyd",
}

// Daemons an earlier prune disabled that apps turned out to need: disableDaemons takes them
// out of disabled.plist again on roots that have them there.
//
//	com.apple.videocodecd: VideoToolbox's decompression sessions. Without it mediaplaybackd
//	crashes at its first video (FigXPCRemoteClientCreateSecondaryConnection on the missing
//	com.apple.coremedia.videocodecd.decompressionsession.xpc) and launchd restarts it every
//	10 s, so an app playing a video through AVPlayer waits on it: Sneaky Sasquatch's two intro
//	videos kept the screen black for about 25 s.
//	com.apple.nanoregistryd, com.apple.nanoregistrylaunchd: NanoRegistry. On the first boot of
//	a Data volume profiled sets TCC overrides while SpringBoard waits for its migration, and
//	tccd asks NanoRegistry for the paired devices: with the daemon gone tccd never answers,
//	and the boot stays on the Apple logo (issue #43).
//	com.apple.dasd: the Duet activity scheduler. PosterBoard makes its poster store (and with it
//	the Home Screen's wallpaper) in a task dasd runs: without it a new Data volume has no
//	wallpaper, ever.
//	com.apple.assistantd: Siri's daemon. Without it the Spotlight app is told again and again
//	that dictation's availability changed, and asks again each time: a processor kept busy
//	for as long as iOS runs.
//	com.apple.chronod: WidgetKit's timelines. Without it no widget has an entry to draw, and
//	the Home Screen's and Today View's widgets stay blank (the GPU is not the cause: SwiftUI's
//	RenderBox draws them on the CPU, RB_DISABLE_GPU=1). It keeps its eager RunAtLoad: see
//	launchdEagerLabels.
//	com.apple.locationd: CoreMotion's daemon. It serves apps' device motion (from the
//	device motion HID service) and tells backboardd's orientation manager which way up the
//	phone is held (from the device orientation one): without it the screen never turns with
//	the phone and the Level does not move.
//	com.apple.mobile.lockdown: lockdownd keeps the device's name (DeviceName in its
//	data_ark.plist); Settings' About > Name sets it over /var/run/lockdown.sock, the local
//	socket launchd makes for it, and without it a new name is not kept.
//	com.apple.sharingd: it also serves the share sheet's activity list (the Mach service
//	com.apple.sharing.sharesheet). Without it every app's share sheet presents empty: its
//	chrome is UIKit's, and the lookup of the service fails (issue #471).
//	com.apple.donotdisturbd: Focus. Settings' Focus pane reads the modes from its
//	com.apple.donotdisturb.service: without it the list is empty and no Focus can be set.
//	com.apple.liveactivitiesd: Live Activities (ActivityKit). The Clock's timers and alarms
//	are AlarmKit's, which alerts through a Live Activity: without it a timer that ends
//	shows nothing, and an app's activity never shows on the Lock Screen.
//	com.apple.photoanalysisd: the Photos widget asks it for featured photos and memories.
//	Without this on-demand service the widget stays on its gray placeholder.
//	com.apple.siriactionsd, com.apple.linkd: App Intents. A Control widget's extension makes
//	its control's action (LaunchAppIntent, LaunchCalculatorOpenIntent, StartTimerControlIntent,
//	BarcodeScannerIntent) a CHSIntentReference, and VoiceShortcutClient asks siriactionsd
//	(com.apple.siri.VoiceShortcuts.xpc) and linkd (com.apple.linkd.autoShortcut) for it.
//	With both disabled the connection is invalidated, the reference is nil and the extension
//	stops: "WidgetKit/ControlAction.swift:58: Fatal error: Can't create CHSIntentReference
//	from LaunchAppIntent: nilError", three rounds of every Control widget at each boot
//	(issues #703, #959). Both start only when asked for.
//	com.apple.intelligentroutingd: mediaremoted's route recommendations. While Control Center,
//	the Lock Screen or a media app shows, mediaremoted holds a session to it, and makes a new
//	one at once when that is invalidated: with the service gone that never ends (mediaremoted,
//	launchd and logd together kept about one processor busy for as long as they showed).
//	com.apple.generativeexperiencesd: Settings asks it for its providers and connects again
//	without a pause where the service is missing: now and then Settings and launchd kept 1.7
//	processors busy, also with Settings in the background.
//	com.apple.amsaccountsd, com.apple.appstored, com.apple.itunesstored,
//	com.apple.jetpackassetd: the App Store's. It looks up com.apple.xpc.amsaccountsd as it
//	opens, and with these disabled the lookup fails ("No such process") and the store shows
//	only that it cannot connect (issue #804). They start only when asked for.
//	com.apple.duetexpertd: Settings' and the Lock Screen's wallpaper gallery (Add New
//	Wallpaper) is the poster suggestions it serves: with the daemon gone the gallery waits on
//	its spinner for good (issue #847).
//	com.apple.mobileassetd: duetexpertd has it make the data vault of its
//	DuetExpertCenterAsset first (MAEnsureDataVault), and aborts when that fails: without
//	mobileassetd duetexpertd ends on a breakpoint each time it starts.
//	com.apple.bookassetd: Apple Books' asset and library daemon. Without its Mach service
//	(com.apple.bookassetd), importing and opening local EPUB/PDF files fails with XPC
//	connection invalidation and leaves the book stuck/unreadable. Starts on demand only.
//	com.apple.financed, com.apple.ScreenTimeAgent: the Wallet and Screen Time widgets
//	open their Core Data stores over XPC. Without these services they retry until
//	chronod's watchdog terminates the extensions.
//	com.apple.dmd: ScreenTimeAgent opens a DMFConnection (CATXPCTransport) to com.apple.dmd
//	and reconnects without a pause when that connection is invalidated: with dmd missing,
//	ScreenTimeAgent and launchd together kept one processor busy for as long as iOS ran.
//	com.apple.homed: Home needs the HomeKit service to finish loading its first screen.
//	com.apple.rapportd: homed looks up com.apple.CompanionLink.
//	com.apple.biomed and com.apple.searchd: assetsd looks up biomed and
//	com.apple.spotlight.IndexAgent. The latter is served by searchd on
//	24B156. The similarly named IndexAgent job serves spotlight.userfs.
var phoneDemandLabels = []string{
	"com.apple.biomed",
	"com.apple.searchd",
	"com.apple.spotlight.IndexAgent",
	"com.apple.homed",
	"com.apple.rapportd",
	"com.apple.amsengagementd",
	"com.apple.devicecheckd",
	"com.apple.ind",
	"com.apple.fairplayd.H2",
	"com.apple.fairplayd.A2",
}

// The app's AppleServicesEnabler restores these same native definitions, but
// fwprep alone owns override migration. Only a missing live job backed by the
// original is evidence of a previous prune; an existing job keeps its user deny.
// Keep this list in sync with AppleServicesEnabler.ENABLE_LABELS (Java QA checks it).
var appleServiceLabels = []string{
	"com.apple.fairplayd.H2",
	"com.apple.fairplayd.A2",
	"com.apple.adid",
	"com.apple.akd",
	"com.apple.appleaccountd",
	"com.apple.appleidsetupd",
	"com.apple.cdpd",
	"com.apple.apsd",
	"com.apple.cloudd",
	"com.apple.amsengagementd",
	"com.apple.devicecheckd",
	"com.apple.ind",
	"com.apple.syncdefaultsd",
	"com.apple.followupd",
}

var launchdReenabledLabels = slices.Concat(phoneDemandLabels, []string{
	"com.apple.videocodecd",
	"com.apple.nanoregistryd",
	"com.apple.nanoregistrylaunchd",
	"com.apple.dasd",
	"com.apple.assistantd",
	"com.apple.chronod",
	"com.apple.locationd",
	"com.apple.mobile.lockdown",
	"com.apple.sharingd",
	"com.apple.donotdisturbd",
	"com.apple.liveactivitiesd",
	"com.apple.photoanalysisd",
	"com.apple.siriactionsd",
	"com.apple.linkd",
	"com.apple.intelligentroutingd",
	"com.apple.generativeexperiencesd",
	"com.apple.amsaccountsd",
	"com.apple.appstored",
	"com.apple.itunesstored",
	"com.apple.jetpackassetd",
	"com.apple.duetexpertd",
	"com.apple.mobileassetd",
	"com.apple.bookassetd",
	"com.apple.financed",
	"com.apple.ScreenTimeAgent",
	"com.apple.dmd",
}, accountServiceLabels)

// Poster (wallpaper) AppExtensions removed from launchd.plist's AppExtensions table. None:
// the wallpaper PosterBoard shows is whichever poster the Data volume has chosen, which can be
// one other than MercuryPosterExtension; with that poster's extension gone from the table the
// Home Screen has no wallpaper (and a folder's backdrop, drawn from it, is blank). Keeping them
// costs some boot time where PosterBoard starts them. The auto-removable proxy apps stay aside
// (data.go).
var launchdDisabledAppExtensions = []string{}

// Daemons that keep their eager RunAtLoad through the prune. A client that asks for a Mach
// service launchd only starts on demand gets an answer only if launchd can start it then;
// the ones here are asked for before anything else is running that could.
//
//	com.apple.chronod: CHSIntentReference, which every Control widget builds while SpringBoard
//	asks for its first entry (WidgetKit/ControlAction.swift:58). With chronod on demand, the
//	initializer returns nil with no error to carry - "Can't create CHSIntentReference from
//	StartTimerControlIntent: nilError" - and the widget traps at the same pc as the others:
//	CalculatorWidget, BarcodeScannerWidgetExtension, WorldClockWidget and
//	LauncherControlExtension, three rounds of four, and the Home Screen never gets an entry
//	(issue #342, a Xiaomi 15 and a Galaxy S23 Ultra with the same twelve traps).
var launchdEagerLabels = map[string]bool{
	"com.apple.chronod": true,
}

// Daemons that keep only their firmware RunAtLoad (KeepAlive and LaunchEvents still go): the
// owners of alerts scheduled before a reboot. A reminder or a timer set earlier fires from its
// daemon's own store, and with the daemon on demand nothing starts it until an app asks, so
// the alert came only once Reminders or Clock was opened (issue #740). On every root but a
// watch, which has no Reminders or Clock of these. Not eager, and not the whole notification
// stack: usernotificationsd and liveactivitiesd start when a client calls, as before.
//
//	com.apple.remindd: Reminders' due-date alerts.
//	com.apple.mobiletimerd: the Clock's alarms and timers.
var launchdStartupLabels = map[string]bool{
	"com.apple.remindd":      true,
	"com.apple.mobiletimerd": true,
}

// Core system daemons whose launchd.plist definitions stay completely untouched (eager
// RunAtLoad/KeepAlive/LaunchEvents preserved). Includes hardware-adjacent daemons whose
// clients spin-loop or stall backboardd if disabled or deferred.
var launchdCoreKeepLabels = map[string]bool{
	"com.apple.SpringBoard":                    true,
	"com.apple.backboardd":                     true,
	"com.apple.runningboardd":                  true,
	"com.apple.logd":                           true,
	"com.apple.UserEventAgent-System":          true,
	"com.apple.containermanagerd":              true,
	"com.apple.configd":                        true,
	"com.apple.distnoted.xpc.daemon":           true,
	"com.apple.fseventsd":                      true,
	"com.apple.mobile.keybagd":                 true,
	"com.apple.mobile.usermanagerd":            true,
	"com.apple.MobileFileIntegrity":            true,
	"com.apple.powerd":                         true,
	"com.apple.powerexceptionsd":               true,
	"com.apple.timed":                          true,
	"com.apple.syslogd":                        true,
	"com.apple.securityd":                      true,
	"com.apple.tccd":                           true,
	"com.apple.trustd":                         true,
	"com.apple.notifyd":                        true,
	"com.apple.cfprefsd.xpc.daemon.system":     true,
	"com.apple.lsd":                            true,
	"com.apple.mDNSResponder.reloaded":         true,
	"com.apple.audiomxd":                       true,
	"com.apple.iconservices.iconservicesagent": true,
	"com.apple.pluginkit.pkd":                  true,
	"com.apple.fonts.fontservicesd":            true,
	"com.apple.filesystems.apfs_iosd":          true,
	"com.apple.ClarityBoard":                   true,
	"com.apple.checkerboard":                   true,
	"com.apple.devicerecoveryassistant":        true,
	"com.apple.dhcp6d":                         true,
	"com.apple.sntpd":                          true,
	"com.apple.bluetoothd":                     true,
	"com.apple.wifid":                          true,
	"com.apple.WirelessRadioManager":           true,
	"com.apple.PerfPowerServices":              true,
	"com.apple.seld":                           true,
	"com.apple.aonsensed":                      true,
	"dev.idroid.installd":                      true,
}

const ownJobPrefix = "/System/Library/LaunchDaemons/dev.idroid."

// A previous prune of an empty job table can still have a current stamp and
// iDroid's own entries. None of those entries is a native firmware job.
func hasNativeJobs(jobs map[string]any) bool {
	for key, raw := range jobs {
		if _, ok := raw.(map[string]any); ok && !strings.HasPrefix(key, ownJobPrefix) {
			return true
		}
	}
	return false
}

// The bool reports a decodable binary cache, not a usable firmware source.
func binaryLaunchdJobs(path string) (map[string]any, bool) {
	raw, err := os.ReadFile(path)
	if err != nil || len(raw) < 8 || string(raw[:8]) != "bplist00" {
		return nil, false
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return nil, false
	}
	jobs, _ := doc["LaunchDaemons"].(map[string]any)
	return jobs, true
}

// Legacy roots have no per-label owner in disabled.plist. Only migrate a
// previous prune when the firmware had the job and the old cache dropped
// it. An existing job, a fresh install or missing evidence keeps the deny.
func syncLaunchdOverrides(root string) error {
	xpc := filepath.Join(root, "System/Library/xpc")
	dir := filepath.Join(root, "private/var/db/com.apple.xpc.launchd")
	product := productName(root)
	watch := product == "Watch OS"
	stamp, err := os.ReadFile(filepath.Join(xpc, ".launchd.pruned"))
	if err == nil && string(stamp) == launchdPruneVersion {
		return disableDaemons(dir, watch, nil)
	}
	labels := func(name string) map[string]bool {
		raw, err := os.ReadFile(filepath.Join(xpc, name))
		if err != nil {
			return nil
		}
		var doc map[string]any
		if _, err := plist.Unmarshal(raw, &doc); err != nil {
			return nil
		}
		jobs, ok := doc["LaunchDaemons"].(map[string]any)
		if !ok {
			return nil
		}
		have := make(map[string]bool)
		for _, rawJob := range jobs {
			job, _ := rawJob.(map[string]any)
			if label, ok := job["Label"].(string); ok {
				have[label] = true
			}
		}
		return have
	}
	original := labels("launchd.plist.orig")
	current := labels("launchd.plist")
	var disabled map[string]any
	for _, label := range phoneDemandLabels {
		if product == "" && (original[label] || current[label]) {
			return fmt.Errorf("restore SystemVersion.plist before choosing launchd policy for %s", label)
		}
		if watch || current != nil || !original[label] {
			continue
		}
		if disabled == nil {
			// A rebuild would erase the last chance to tell a user deny
			// from an old prune. Do not change either file on ambiguity.
			raw, err := os.ReadFile(filepath.Join(dir, "disabled.plist"))
			if os.IsNotExist(err) {
				break
			}
			if err != nil {
				return err
			}
			if _, err := plist.Unmarshal(raw, &disabled); err != nil {
				return fmt.Errorf("read legacy disabled.plist: %w", err)
			}
		}
		if disabled[label] == true {
			return fmt.Errorf("restore the previous launchd.plist to reconcile the disabled override for %s", label)
		}
	}
	var restored []string
	for _, label := range launchdReenabledLabels {
		if current != nil && original[label] && !current[label] {
			restored = append(restored, label)
		}
	}
	return disableDaemons(dir, watch, restored)
}

// Android may still boot this phone root. Independent checks can run even
// when the live jobs must be left alone. "data" still reports the failure.
type launchdSourceError struct {
	error
	stagingDir         string // set only for a dictionary with current registrations
	registrationFailed bool   // failed to write our jobs to the current table
}

func (e launchdSourceError) Unwrap() error { return e.error }

// A failed cache or marker write can leave a usable native table even after
// the old policy marker has been retired. Preserve the write error separately from
// source failures; jobCmd must verify the live table before independent work.
type launchdWriteError struct{ error }

func (e launchdWriteError) Unwrap() error { return e.error }

// pruneLaunchdCache rewrites /System/Library/xpc/launchd.plist (the firmware's sole job
// cache) from a preserved .orig copy: core daemons stay untouched, disabled daemons are
// removed from LaunchDaemons (so launchd never registers their MachServices or spawns them
// on demand), and all other daemons lose eager RunAtLoad/KeepAlive/LaunchEvents while
// keeping their MachServices intact so they still launch on demand.
func pruneLaunchdCache(root string) error {
	xpcDir := filepath.Join(root, "System/Library/xpc")
	cachePath := filepath.Join(xpcDir, "launchd.plist")
	origPath := cachePath + ".orig"
	stampPath := filepath.Join(xpcDir, ".launchd.pruned")

	_, cacheErr := os.Stat(cachePath)
	_, origErr := os.Stat(origPath)
	if os.IsNotExist(cacheErr) && os.IsNotExist(origErr) {
		return nil
	}
	source := origPath
	if os.IsNotExist(origErr) {
		source = cachePath
	}

	// The stamp identifies a reused root even if its backup is missing.
	// In that case inspect the live dictionary when reading the source below.
	stamp, stampErr := os.ReadFile(stampPath)
	current := stampErr == nil && string(stamp) == launchdPruneVersion
	maintainable := current || (stampErr == nil && legacyLaunchdStamp(stamp))
	canReconcile := false
	if maintainable && origErr == nil {
		jobs, binary := binaryLaunchdJobs(cachePath)
		if current && binary && (hasNativeJobs(jobs) || isWatch(root)) {
			return nil
		}
		canReconcile = jobs != nil
	}

	sourceError := func(err error) error {
		if canReconcile {
			// A supported binary dictionary can carry our jobs even if a
			// native value is malformed. Never promote it or stamp a retry.
			if jobErr := ensureOwnJobs(root); jobErr != nil {
				joined := errors.Join(err, jobErr)
				if _, failedWrite := jobErr.(ownJobWriteError); failedWrite && source == origPath {
					return launchdSourceError{error: joined, registrationFailed: true}
				}
				return joined
			}
			return launchdSourceError{error: err, stagingDir: xpcDir}
		}
		// A separate original and native live jobs identify a reused root
		// even if the stamp was lost. Leave the live bytes intact regardless
		// of whether the original failed to read, decode or validate.
		if source == origPath && !current && !isWatch(root) {
			if jobs, _ := binaryLaunchdJobs(cachePath); hasNativeJobs(jobs) {
				err = fmt.Errorf("%w; restore the matching firmware's original launchd.plist as launchd.plist.orig and retry", err)
				return launchdSourceError{error: err}
			}
		}
		return err
	}
	if source == origPath && origErr != nil {
		return sourceError(origErr)
	}
	raw, err := os.ReadFile(source)
	if err != nil {
		return sourceError(fmt.Errorf("read %s: %w", filepath.Base(source), err))
	}
	var doc map[string]any
	format, err := plist.Unmarshal(raw, &doc)
	if err != nil {
		return sourceError(fmt.Errorf("unmarshal %s: %w", filepath.Base(source), err))
	}
	// Check the table ensureOwnJobs needs before saving a first backup or
	// replacing live jobs. A pruned cache cannot stand in for a broken original.
	product := productName(root)
	watch := product == "Watch OS"
	lds, ok := doc["LaunchDaemons"].(map[string]any)
	// This also covers a damaged live cache with a current stamp, where
	// syncLaunchdOverrides did not need to inspect the firmware table.
	if product == "" {
		for _, rawJob := range lds {
			job, _ := rawJob.(map[string]any)
			label, _ := job["Label"].(string)
			if slices.Contains(phoneDemandLabels, label) {
				return fmt.Errorf("restore SystemVersion.plist before choosing launchd policy for %s", label)
			}
		}
	}
	// Do not replace a released watch table with an empty separate
	// backup just because an unrelated phone policy changed.
	if (!watch || (maintainable && source == origPath)) && (!ok || !hasNativeJobs(lds)) {
		if maintainable && source == cachePath && format == plist.BinaryFormat {
			canReconcile = lds != nil
		}
		return sourceError(fmt.Errorf("%s has no usable LaunchDaemons", filepath.Base(source)))
	}
	if source == cachePath {
		// A previous prune can leave many native jobs yet lack every
		// newly restored service. Never promote that table to firmware.
		if !os.IsNotExist(stampErr) {
			err := fmt.Errorf("restore the matching firmware's launchd.plist.orig before pruning a previously prepared root")
			if !watch && format == plist.BinaryFormat {
				return launchdSourceError{error: err}
			}
			return err
		}
		if err := writeFileAtomic(origPath, raw); err != nil {
			return fmt.Errorf("backup launchd.plist: %w", err)
		}
	}

	pruneLaunchdDocFor(doc, watch)
	// iDroid's own jobs go into the same write: a cache made again from .orig never stands
	// without them, whatever happens after this. (They are built for the phone's system.)
	if !watch {
		ownJobs(root, lds)
		// Java owns this optional registration and its stale-file cleanup.
		// Keep an already registered job across the rebuild: if the final
		// marker fails, Java must not add jobs on that failed migration.
		if source == origPath {
			live, _ := binaryLaunchdJobs(cachePath)
			const key = "/System/Library/LaunchDaemons/org.idroid.sapd.plist"
			if job, ok := live[key].(map[string]any); ok && job["Label"] == "org.idroid.sapd" {
				lds[key] = job
			}
		}
	}

	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	// An older binary must not trust its old stamp if interrupted after
	// the cache replacement but before the new policy stamp is published.
	// Only a readable marker can make an older binary trust this policy.
	// Leave an invalid stamp path in place so publication still reports it.
	if stampErr == nil {
		if err := os.Remove(stampPath); err != nil && !os.IsNotExist(err) {
			return fmt.Errorf("clear previous launchd stamp: %w", err)
		}
	}
	if err := writeFileAtomic(cachePath, out); err != nil {
		return launchdWriteError{fmt.Errorf("write launchd.plist: %w", err)}
	}
	if err := writeFileAtomic(stampPath, []byte(launchdPruneVersion)); err != nil {
		return launchdWriteError{err}
	}
	return nil
}

// On a watch the system application is Carousel, and the daemons that keep a phone in
// touch with its watch are the watch's own: they stay.
var watchKeepLabels = map[string]bool{
	"com.apple.Carousel": true,
}
var watchOwnLabels = map[string]bool{
	"com.apple.nanoprefsyncd.2":            true,
	"com.apple.wcd":                        true,
	"com.apple.pairedsyncd":                true,
	"com.apple.bulletindistributord":       true,
	"com.apple.nanophone":                  true,
	"com.apple.companioninferenceserviced": true,
	"com.apple.nanotimekitcompaniond":      true,
	"com.apple.watchpresenced":             true,
}

// Disabled on a watch only: healthlited asserts the Mach timebase is the Apple chips' 125/3,
// and here the guest reads the host's counter, whose rate is the host's. locationd: a watch's
// registry has no motion sensors to serve (registry.go), and it was never run there.
var watchDisabledLabels = append([]string{
	"com.apple.healthlited",
	"com.apple.locationd",
}, phoneDemandLabels...)

// productName returns SystemVersion.plist's ProductName for root, or "" if unavailable.
func productName(root string) string {
	b, err := os.ReadFile(filepath.Join(root, "System/Library/CoreServices/SystemVersion.plist"))
	if err != nil {
		return ""
	}
	var sv struct{ ProductName string }
	if _, err := plist.Unmarshal(b, &sv); err != nil {
		return ""
	}
	return sv.ProductName
}

// isWatch says whether the root's firmware is watchOS (SystemVersion.plist's ProductName).
func isWatch(root string) bool { return productName(root) == "Watch OS" }

// isMac says whether the root's firmware is macOS (SystemVersion.plist's ProductName).
func isMac(root string) bool { return productName(root) == "macOS" }

// disabledLabels are the labels disabled on the root's kind of device.
func disabledLabels(watch bool) []string {
	if !watch {
		return launchdDisabledLabels
	}
	var out []string
	for _, l := range launchdDisabledLabels {
		if !watchOwnLabels[l] {
			out = append(out, l)
		}
	}
	out = append(out, watchDisabledLabels...)
	return append(out, accountServiceLabels...)
}

func pruneLaunchdDoc(doc map[string]any) { pruneLaunchdDocFor(doc, false) }

func pruneLaunchdDocFor(doc map[string]any, watch bool) {
	if lds, ok := doc["LaunchDaemons"].(map[string]any); ok {
		disabled := map[string]bool{}
		for _, l := range disabledLabels(watch) {
			disabled[l] = true
		}
		for key, rawJob := range lds {
			job, ok := rawJob.(map[string]any)
			if !ok {
				continue
			}
			label, _ := job["Label"].(string)
			if launchdCoreKeepLabels[label] || launchdEagerLabels[label] || (watch && watchKeepLabels[label]) {
				continue
			}
			if disabled[label] {
				delete(lds, key)
				continue
			}
			// Keep MachServices (and all other attributes) so user-facing daemons start on demand.
			if watch || !launchdStartupLabels[label] {
				delete(job, "RunAtLoad")
			}
			delete(job, "KeepAlive")
			delete(job, "LaunchEvents")
		}
	}
	if appex, ok := doc["AppExtensions"].(map[string]any); ok {
		for _, key := range launchdDisabledAppExtensions {
			delete(appex, key)
		}
	}
}

// GuestFiles installs the bundled daemons in /usr/libexec before launchd starts.
const installerJobKey = "/System/Library/LaunchDaemons/dev.idroid.installd.plist"
const dnsJobKey = "/System/Library/LaunchDaemons/dev.idroid.dns.plist"
const cellularJobKey = "/System/Library/LaunchDaemons/dev.idroid.cellular.plist"
const cellularStatusJobKey = "/System/Library/LaunchDaemons/dev.idroid.cellular.status.plist"
const cellularStatusEnabled = "private/var/db/idroid/ct-status.enabled"
const cellularNativeJobKey = "/System/Library/LaunchDaemons/dev.idroid.cellular.native.plist"
const cellularNativeEnabled = "private/var/db/idroid/ct-native.enabled"
const locationJobKey = "/System/Library/LaunchDaemons/dev.idroid.location.plist"
const mdnsJobKey = "/System/Library/LaunchDaemons/com.apple.mDNSResponder.plist"

func installerJob() map[string]any {
	return map[string]any{
		"Label":            "dev.idroid.installd",
		"ProgramArguments": []any{"/usr/libexec/idroid-installd"},
		"UserName":         "root",
		"RunAtLoad":        true,
		"KeepAlive":        true,
		"ProcessType":      "Background",
	}
}

func locationJob() map[string]any {
	return map[string]any{
		"Label":            "dev.idroid.location",
		"ProgramArguments": []any{"/usr/libexec/idroid-location"},
		"UserName":         "root",
		"RunAtLoad":        true,
		"KeepAlive":        map[string]any{"SuccessfulExit": false},
		"ProcessType":      "Background",
	}
}

// Distinguish a failed publication from losing the live dictionary on reread.
type ownJobWriteError struct{ error }

func (e ownJobWriteError) Unwrap() error { return e.error }

// ensureOwnJobs puts iDroid's daemons into /System/Library/xpc/launchd.plist where they are
// missing or differ (`fwprep data`, and `fwprep job`, which the app runs before each boot).
// pruneLaunchdCache puts them in too when it makes the cache again from the firmware's.
func ensureOwnJobs(root string) error {
	if isWatch(root) {
		return nil // iDroid's daemons are built for the phone's system
	}
	cachePath := filepath.Join(root, "System/Library/xpc/launchd.plist")
	raw, err := os.ReadFile(cachePath)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read launchd.plist: %w", err)
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return fmt.Errorf("unmarshal launchd.plist: %w", err)
	}
	lds, ok := doc["LaunchDaemons"].(map[string]any)
	if !ok {
		return fmt.Errorf("launchd.plist has no LaunchDaemons")
	}
	if !ownJobs(root, lds) {
		return nil
	}
	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	if err := writeFileAtomic(cachePath, out); err != nil {
		return ownJobWriteError{fmt.Errorf("write launchd.plist: %w", err)}
	}
	return nil
}

// ownJobs puts iDroid's jobs into a cache's LaunchDaemons: the installer always, the DNS
// stand-in where its binary is (and mDNSResponder then gives up its service). Says whether
// anything changed.
func ownJobs(root string, lds map[string]any) bool {
	want := installerJob()
	changed := !reflect.DeepEqual(lds[installerJobKey], want)
	lds[installerJobKey] = want
	mdns, _ := lds[mdnsJobKey].(map[string]any)
	services, _ := mdns["MachServices"].(map[string]any)
	const service = "com.apple.dnssd.service"
	_, err := os.Stat(filepath.Join(root, "usr/libexec/idroid-dns"))
	if err == nil && services != nil {
		// Started with the system, not by its first DNS-SD request: libc's lookups reach
		// mDNSResponder through its own socket, and resolve only once idroid-dns has published
		// en0's service with its server (guest/dns/idroid-dns.c).
		job := map[string]any{
			"Label":            "dev.idroid.dns",
			"ProgramArguments": []any{"/usr/libexec/idroid-dns"},
			"UserName":         "mobile",
			"MachServices":     map[string]any{service: true},
			"RunAtLoad":        true,
			"KeepAlive":        true,
		}
		changed = changed || services[service] != nil || !reflect.DeepEqual(lds[dnsJobKey], job)
		delete(services, service)
		lds[dnsJobKey] = job
	} else if os.IsNotExist(err) && lds[dnsJobKey] != nil && services != nil {
		delete(lds, dnsJobKey)
		services[service] = true
		changed = true
	}
	// The phone has no identity override (identity.go). Install only our own
	// on-demand endpoint, without changing any Apple job or booting a radio.
	bin, binErr := os.Lstat(filepath.Join(root, "usr/libexec/idroid-cellular"))
	_, identityErr := os.Lstat(filepath.Join(root, registryDir, identityFile))
	if binErr == nil && bin.Mode().IsRegular() && os.IsNotExist(identityErr) {
		job := map[string]any{
			"Label":            "dev.idroid.cellular",
			"ProgramArguments": []any{"/usr/libexec/idroid-cellular"},
			"UserName":         "mobile",
			"MachServices":     map[string]any{"dev.idroid.cellular": true},
		}
		changed = changed || !reflect.DeepEqual(lds[cellularJobKey], job)
		lds[cellularJobKey] = job
	} else if lds[cellularJobKey] != nil {
		delete(lds, cellularJobKey)
		changed = true
	}
	// Optional read-only raw CT ingress. Never steal an existing owner's
	// service or make the ordinary phone/watch boot depend on this experiment.
	const ctStatusService = "com.apple.commcenter.xpc"
	marker, markerErr := os.Lstat(filepath.Join(root, cellularStatusEnabled))
	statusEnabled := lds[cellularJobKey] != nil && markerErr == nil && marker.Mode().IsRegular()
	for key, raw := range lds {
		if key == cellularStatusJobKey {
			continue
		}
		job, _ := raw.(map[string]any)
		ports, _ := job["MachServices"].(map[string]any)
		if _, exists := ports[ctStatusService]; exists {
			statusEnabled = false
		}
	}
	if statusEnabled {
		job := map[string]any{
			"Label":            "dev.idroid.cellular.status",
			"ProgramArguments": []any{"/usr/libexec/idroid-cellular", "--native-ps-status"},
			"UserName":         "mobile",
			"MachServices":     map[string]any{ctStatusService: true},
		}
		changed = changed || !reflect.DeepEqual(lds[cellularStatusJobKey], job)
		lds[cellularStatusJobKey] = job
	} else if lds[cellularStatusJobKey] != nil {
		delete(lds, cellularStatusJobKey)
		changed = true
	}
	// Native subscription publication is independently reversible. Another
	// service owner always wins; keep the original phone/watch boot policy.
	const ctNativeService = "com.apple.commcenter.coretelephony.xpc"
	nativeBin, nativeErr := os.Lstat(filepath.Join(root, "usr/libexec/idroid-ctservice"))
	nativeMarker, nativeMarkerErr := os.Lstat(filepath.Join(root, cellularNativeEnabled))
	nativeEnabled := lds[cellularJobKey] != nil && nativeErr == nil && nativeBin.Mode().IsRegular() &&
		nativeMarkerErr == nil && nativeMarker.Mode().IsRegular()
	for key, raw := range lds {
		if key == cellularNativeJobKey {
			continue
		}
		job, _ := raw.(map[string]any)
		ports, _ := job["MachServices"].(map[string]any)
		if _, exists := ports[ctNativeService]; exists {
			nativeEnabled = false
		}
	}
	if nativeEnabled {
		job := map[string]any{
			"Label":            "dev.idroid.cellular.native",
			"ProgramArguments": []any{"/usr/libexec/idroid-ctservice"},
			"UserName":         "mobile",
			"MachServices":     map[string]any{ctNativeService: true},
		}
		changed = changed || !reflect.DeepEqual(lds[cellularNativeJobKey], job)
		lds[cellularNativeJobKey] = job
	} else if lds[cellularNativeJobKey] != nil {
		delete(lds, cellularNativeJobKey)
		changed = true
	}
	// The location daemon (guest/location), where the app has put it there: it runs from the
	// start and is started again unless it ended by itself (an iOS without the interface it
	// uses).
	_, err = os.Stat(filepath.Join(root, "usr/libexec/idroid-location"))
	if err == nil {
		job := locationJob()
		changed = changed || !reflect.DeepEqual(lds[locationJobKey], job)
		lds[locationJobKey] = job
	} else if os.IsNotExist(err) && lds[locationJobKey] != nil {
		delete(lds, locationJobKey)
		changed = true
	}
	return changed
}

func jobCmd(args []string) (result error) {
	fl := flag.NewFlagSet("job", flag.ExitOnError)
	root := fl.String("root", "", "the root")
	bluetoothName := fl.Bool("bluetooth-name", false, "seed a missing Bluetooth computer name from iOS")
	packages := fl.Bool("packages", false, "register the launch daemons of the rootless bootstrap's packages")
	ctStatus := fl.Bool("ct-status", false, "opt in to the read-only native cellular status endpoint")
	noCtStatus := fl.Bool("no-ct-status", false, "remove the read-only native cellular status endpoint opt-in")
	ctNative := fl.Bool("ct-native", false, "opt in to native CT descriptor/context publication")
	noCtNative := fl.Bool("no-ct-native", false, "remove the native CT publication opt-in")
	fl.Parse(args)
	if *root == "" || fl.NArg() != 0 {
		usage()
	}
	if *ctNative && *noCtNative {
		return fmt.Errorf("-ct-native and -no-ct-native are mutually exclusive")
	}
	if *ctStatus && *noCtStatus {
		return fmt.Errorf("-ct-status and -no-ct-status are mutually exclusive")
	}
	marker := filepath.Join(*root, cellularStatusEnabled)
	if *ctStatus {
		if err := os.MkdirAll(filepath.Dir(marker), 0o755); err != nil {
			return fmt.Errorf("create cellular status opt-in: %w", err)
		}
		if err := writeFileAtomic(marker, []byte("enabled\n")); err != nil {
			return fmt.Errorf("write cellular status opt-in: %w", err)
		}
	} else if *noCtStatus {
		if err := os.Remove(marker); err != nil && !os.IsNotExist(err) {
			return fmt.Errorf("remove cellular status opt-in: %w", err)
		}
	}
	nativeMarker := filepath.Join(*root, cellularNativeEnabled)
	if *ctNative {
		if err := os.MkdirAll(filepath.Dir(nativeMarker), 0o755); err != nil {
			return fmt.Errorf("create native CT opt-in: %w", err)
		}
		if err := writeFileAtomic(nativeMarker, []byte("enabled\n")); err != nil {
			return fmt.Errorf("write native CT opt-in: %w", err)
		}
	} else if *noCtNative {
		if err := os.Remove(nativeMarker); err != nil && !os.IsNotExist(err) {
			return fmt.Errorf("remove native CT opt-in: %w", err)
		}
	}
	// macOS has its own offline launchd pruning (pruneMacLaunchd) and no iOS guest daemons,
	// so `fwprep job` refreshes macOS launchd pruning, shared-cache patches, the DNS bridge
	// job (after cache repairs, which may re-prune launchd from .orig), and the login
	// background and password hint for older roots.
	if isMac(*root) {
		if err := refreshMacLaunchd(*root); err != nil {
			return err
		}
		if err := refreshMacCachePatches(*root); err != nil {
			return err
		}
		if err := ensureMacDNSJob(*root); err != nil {
			return err
		}
		if err := ensureMacDisplayOverride(*root); err != nil {
			return err
		}
		// Like Wi-Fi on iOS: a damaged preferences file must not stop the boot.
		if err := syncMacEthernet(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set macOS's Ethernet address: %v\n", err)
		}
		if err := preferMacLoginJPEG(*root); err != nil {
			return err
		}
		if err := refreshMacLoginHint(*root); err != nil {
			return err
		}
		return refreshMacDefaultWallpaper(*root)
	}
	// Revocation is independent of later cache/index maintenance. A stale
	// native job must not survive an opt-out just because an unrelated
	// disabled.plist or bundle cannot be read. Each daemon also checks its
	// marker before starting in case publishing this table itself fails.
	if *noCtNative || *noCtStatus {
		if err := ensureOwnJobs(*root); err != nil {
			return err
		}
	}
	// The app still boots after unrelated job/cache failures. This independent iOS
	// repair must run on those returns too, without interrupting the other jobs.
	defer func() { result = errors.Join(result, quarantineBrokenPosters(*root)) }()
	// A root prepared by an older fwprep gets this one's daemon lists without a firmware
	// install. The disabled overrides first, then the cache, which is made again from .orig
	// with iDroid's jobs in it and stamped only once written. A current stamp alone
	// does not establish that the live jobs survived a previous write.
	// The app boots even if job fails. A broken staged bundle must not strand
	// the independent launchd migration (including the Store's on-demand jobs).
	// Packages' daemons go first where this boot is to have none (the setting off, a safe
	// boot), whatever fails after this: a boot meant to be without them must not start the
	// ones an earlier boot registered.
	var packagesErr error
	if !*packages {
		if packagesErr = syncPackageJobs(*root, false); packagesErr != nil {
			packagesErr = fmt.Errorf("the packages' launch daemons are still registered: %w", packagesErr)
		}
	}
	if packagesErr != nil {
		defer func() { result = errors.Join(packagesErr, result) }()
	}
	// Before what may fail and end this, too: the list of the daemons tweaks ask for is made
	// of the tweaks there are now, and a boot must not go by the one of an earlier boot.
	if err := syncTweakDaemons(*root, *packages && !isWatch(*root)); err != nil {
		fmt.Fprintf(os.Stderr, "fwprep: cannot list the daemons tweaks ask for: %v\n", err)
	}
	stageErr := stageSystemApps(*root)
	jobErr := syncLaunchdOverrides(*root)
	if jobErr == nil {
		jobErr = pruneLaunchdCache(*root)
	}
	// Old roots used to ignore index errors and still run independent
	// maintenance. Keep that path, but report the error for migration retry.
	// Malformed bundles still defer cache work.
	if errors.Is(stageErr, errLaunchIndex) {
		defer func() { result = errors.Join(stageErr, result) }()
	} else if stageErr != nil {
		if jobErr == nil {
			jobErr = ensureOwnJobs(*root)
		}
		return errors.Join(stageErr, jobErr)
	}
	source, recoverable := jobErr.(launchdSourceError)
	product := productName(*root)
	legacyTableReady := false
	if jobErr != nil && (product == "iPhone OS" || product == "Watch OS") {
		// A released phone or watch can retain usable native jobs even when
		// replacement failed after retiring its marker. Verify the live binary
		// table in either case, without restoring the marker or promoting it.
		xpc := filepath.Join(*root, "System/Library/xpc")
		stamp, stampErr := os.ReadFile(filepath.Join(xpc, ".launchd.pruned"))
		_, publicationFailed := jobErr.(launchdWriteError)
		if publicationFailed || (stampErr == nil && legacyLaunchdStamp(stamp)) {
			live := filepath.Join(xpc, "launchd.plist")
			if jobs, _ := binaryLaunchdJobs(live); hasNativeJobs(jobs) {
				// Preserve the old registration handoff without treating the
				// live table as firmware or advancing the migration stamp.
				// A failed registration still permits independent cache work.
				legacyTableReady = true
				recoverable = true
				jobErr = errors.Join(jobErr, ensureOwnJobs(*root))
			}
		}
	}
	// Android can boot after a failed launchd override or cache write.
	// On a new early-error path, require a known phone before repairing en0.
	if product == "iPhone OS" || (product != "Watch OS" && (jobErr == nil || recoverable)) {
		if err := syncNetworkPreferences(*root, true, *bluetoothName); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot refresh network preferences: %v\n", err)
		}
	}
	if jobErr != nil && !recoverable {
		return jobErr
	}
	// A verified native table needs no staging. Other source errors keep the
	// existing staging requirement before allowing in-place cache work.
	inPlace := jobErr == nil || legacyTableReady
	if !legacyTableReady && source.stagingDir != "" {
		// An already correct installer makes ensureOwnJobs a no-op. Check
		// staging for both missing and invalid originals without replacing either.
		tmp, err := os.CreateTemp(source.stagingDir, "launchd.plist.orig.tmp-*")
		if err == nil {
			err = errors.Join(tmp.Close(), os.Remove(tmp.Name()))
		}
		inPlace = err == nil
		if err != nil {
			jobErr = errors.Join(jobErr, err)
		}
	}
	var cacheErr error
	if inPlace {
		cacheErr = refreshCachePatches(*root)
		if cacheErr == nil {
			cacheErr = refreshSoftPacga(*root, pacgaByCore)
		}
	}
	cryptex := filepath.Join(*root, "private/preboot/Cryptexes/OS", iosCacheDir)
	if !inPlace {
		// Check pending targets not covered by the cryptex update below:
		// a System cache, or either cache if registration blocked publication.
		dir, _, _ := pendingCachePatches(*root)
		if dir != "" && (dir != cryptex || source.registrationFailed) {
			return errors.Join(jobErr, updateCPUOverlay(dir, false))
		}
		if source.registrationFailed {
			return jobErr
		}
	}
	if jobErr != nil || cacheErr != nil {
		if jobErr == nil {
			jobErr = ensureOwnJobs(*root)
		}
		// A current cache stamp does not validate the separate CPU overlay.
		if cacheErr == nil {
			cacheErr = saveCPUOverlay(cryptex)
		}
		return errors.Join(jobErr, cacheErr)
	}
	if err := ensureOwnJobs(*root); err != nil {
		return err
	}
	// After the cache is whole: a package's job must not keep the system's from being made.
	// (Taking them out was done first, and again here costs a look at the cache.)
	if err := syncPackageJobs(*root, *packages && !isWatch(*root)); err != nil {
		if !*packages {
			return fmt.Errorf("the packages' launch daemons are still registered: %w", err)
		}
		fmt.Fprintf(os.Stderr, "fwprep: cannot register the packages' launch daemons: %v\n", err)
	}
	if err := saveCPUOverlay(cryptex); err != nil {
		return err
	}
	clearSetAside(*root)
	return nil
}
