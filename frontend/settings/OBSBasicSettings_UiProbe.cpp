/* OBS_PREGATE_UIPROBE-START */
/* The pre-gate UI probe: a script that drives this dialog through its real widgets and reports what Qt's
 * own layout machinery says about them - geometry, size constraints, the widget text, and pixels.
 *
 * Why the probe runs inside the process: Qt knows its own layout, and a picture of the screen cannot answer
 * the two questions a settings-page bug actually poses. (a) QWidget::grab() renders a widget at its full
 * size, so a grab of a scroll area's content widget carries the rows the viewport hides - the encoder detail
 * pane sat below the list, off-screen, in every screenshot of a page that was scrolled to the top.
 * (b) minimumSizeHint()/sizeHint()/minimumWidth() name the constraint that makes a page wider than the
 * dialog, which is the *cause* of clipped controls; a screenshot only shows the effect, and UI Automation
 * reports neither - it cannot see inside the dialog's scroll areas at all. The dialog is modal, may sit on a
 * second monitor, and runs at 200% scaling, so both the geometry and the pixels are read from the widget
 * rather than off the display.
 *
 * It is a test surface, not a diagnostic bolted on: env-gated like every other pre-gate hook, armed by an
 * OBS_PREGATE_ACTIONS verb, asserted by test/pre-gate/cases/t42-ui-probe-layout.ps1, and documented in
 * test/ui-probe/README.md (verbs, recipes, what each verdict means) and AGENTS.md section 8.
 * It is compiled in unconditionally because the suite gates with the one binary it built (AGENTS.md section
 * 3), and it does nothing at all - no timer, no file, no log line - until OBS_PREGATE_UIPROBE names a
 * directory.
 *
 * TWO ARMS, ONE SCRIPT. A step chain is a QTimer chain, and a timer needs a live object to hang on: the chain
 * dies with its parent, which is what stops a script firing into a widget tree that went away mid-run. There
 * are now two parents to choose from, and the choice is which widgets the case is allowed to measure:
 *   settings@<s>   the chain lives on THIS dialog. OBSBasic opens it through the menu action, the way a person
 *                  does, so every page is populated. This is the arm for the verbs that name a widget of the
 *                  dialog: page:, tab:, field:, combo:, check:, spin:, text:, type:, list:, row:, pick:,
 *                  geom:, names:, data:, label:, layout:, owner:, find:, json:, headroom: (a read, `=<text>` for a typed
 *                  commit, `:click` to click the field (press AND release - the gesture a hand makes),
 *                  `:arrow` to steer the open popup with the keyboard,
 *                  grab:/shot:/win:/w:, size:, scroll:, changed:.
 *   mainprobe@<s>  the chain lives on the MAIN WINDOW and no dialog is built at all. It dispatches only the
 *                  family in UiProbeMainWindowVerbs (main:, maindock:, mainmenu:, mainpick:, mainlabel:,
 *                  mainlist:, mainclick:, gridmode:, gridmenu:, griddrag:, gridmove:, gridgesture:, scenemove:,
 *                  scenegesture:, sceneadd:, folderadd:, folderread:, dialog:), every one of which resolves its
 *                  target from OBSBasic::Get() - the docks and the scene tree are children of OBSBasic, not of
 *                  this dialog. A case that measures a dock therefore no longer puts a modal Settings page on
 *                  the developer's desktop to pump its steps, which is what six of them did until 2026-12-11
 *                  with nothing on that page ever asserted on. A step that names one of the dialog's verbs under
 *                  this arm answers MISS, so switching a case to it cannot quietly measure less than it asked.
 *
 * OBS_PREGATE_UIPROBE=<dir>     where the grabs are written (created if needed); unset = probe disabled
 * OBS_PREGATE_UISTEPS=<a,b,c>   the step script (default "page:output,geom,grab:tab", which is the dialog arm's:
 *                               the main-window arm has no default - a script is the whole point of it)
 *
 * A CHANNEL, NOT A VERB - the top-level window witness (PregateTopLevelWatcher / ArmUiProbeTopLevelWatch).
 * Every verb measures the dialog AFTER it exists, so a window that appears and vanishes inside the dialog's own
 * constructor is invisible to all of them; that is how a parentless widget shown by its own build pass (the
 * resolution-override row, 2026-12-23) reached a person's desktop as a black box titled "obs64" with no log line
 * anywhere. Armed by OBSBasic's settings@ action BEFORE the dialog is built, it logs one line per Show of a
 * top-level widget:
 *     pregate-ui toplevel: SHOW class='QWidget' obj='' title='' size=496x60 pos=634,251 qparent='-' type=0x1
 * and the rule a case reads is the shape of that line: a plain window (type=0x1) carrying neither obj nor title
 * is a widget that escaped into being a window of its own. A menu is type=0xb and a tooltip 0xd, so the popups
 * the probe itself opens never trip it, and Qt's own helper windows (the tray message window, the platform
 * observer windows) are filtered out where they are created. t105 asserts it; the filter logs and returns false,
 * so it observes events and changes none.
 *
 * Verbs (every step runs <delay> ms after the previous one, 300 by default, which is what a widget rebuild -
 * a properties view, a destination card, the encoder detail column - needs to settle before it is measured):
 *   page:<i|name>      settings page: 0 general, 1 appearance, 2 output, 3 audio, 4 video,
 *                      5 hotkeys, 6 a11y, 7 advanced (names: general, appearance, output, audio,
 *                      video, hotkeys, a11y, advanced). The Stream page was removed from the form, so
 *                      its index is gone: a step that names it is a MISS, never a silent no-op.
 *   tab:<i>            the page's inner QTabWidget (the Output tab: 0 streaming, 1 recording, 2 audio,
 *                      3 replay buffer). A HIDDEN tab is a MISS, never a silent switch to a page the user
 *                      cannot reach: the Audio tab is hidden while its bitrates live in the encoder defs.
 *   pick:<row>         select a row of the first QListWidget of the current page
 *   pick:<name>:<row>  ... the named one, e.g. pick:encoderDefsList:1
 *   row:<name>         log the current row of a list (empty name: the page's first list); row:<name>:<tag>
 *                      tags the note, so the same query can be asked twice in one script
 *   idstate:<id>       why the Add dialog will or will not hand out one id: taken=/retired=/reserved=, the
 *                      suggested= makeId() answers for that base, and holders=N ['..'] - the same list the
 *                      refusal quotes, or holders=0 [] when nothing holds it (never ['']: an empty quoted
 *                      pair reads as one holder whose name was lost). A name is held while the [Stream-<id>]
 *                      section, one of the id's files (service_/stream_/stream_encoder_/provider_ with their
 *                      .bak/.tmp), an encoder definition, another card's shared_from track, or a connection
 *                      the session still has up can reach it; reserved=yes with holders=0 is a bug in this
 *                      verb, not a rule (9.21). And the ghost columns, which a reusable id made worth
 *                      printing: refs=/refs_video=/refs_audio=/refs_renditions= (the model's staged reference
 *                      list for that id), preview=/preview_renditions= (the fetched ladder document still
 *                      keyed by it), staged_keys=N ['..'] (the [Stream-<id>] keys the page staged and has not
 *                      applied), ladder_rows=N (this dialog's own staged rendition rows) and
 *                      pool_ghost_defs=N ['label'] (the pool's defs the app fabricated for a card nobody
 *                      names). Every column prints at zero too: all zeroes after a Remove+Apply is the state
 *                      a re-added card must show, or it inherits its predecessor's ladder, cost line and ask
 *                      budget (9.14, 9.5).
 *   mtv:<id>           the ladder address of one destination and every source it can come from, in both
 *                      views: address=/own=/service=/service_setting= as the profile has it saved, and
 *                      staged=/staged_service= as the open dialog has it - a card answers from the staged
 *                      view, and the pair separates an endpoint just picked from one already applied.
 *                      staged_keys=N counts the [Stream-<id>] keys the dialog has staged and the profile
 *                      has not been given yet - the channel a Cancel test asserts (AGENTS 9.12)
 *                      address='..' (the value the code resolves - the destination's own, else the address
 *                      its service ships), own='..' (what the card's OWN service_<id>.json carries, and nothing
 *                      else - the read is ownServiceSetting(). "(not owned: follows the profile's service)" for a
 *                      card with no file of its own, "(empty)" for one that owns a file and wrote nothing in it.
 *                      serviceSetting() resolves the endpoint - the profile's service, and the fields a built-in
 *                      provider ships (rtmp-common.c copies services.json out) - so it belongs in service_setting=
 *                      only: the box is a view of the card's own value, not of what its provider ships (t68), service='..'
 *                      (the id createService resolved, or "(no service object)"), service_setting='..'
 *                      (the address that service carries, which is what a built-in provider ships), doc='
 *                      none|usable|not-a-ladder' with doc_bytes='..' (the profile's ladder document -
 *                      MultitrackVideoConfigOverride - in the state the session acts on: the retired Stream
 *                      tab's box wrote its text wrapped ({"text":"…"}), the unwrapped document is the encoder
 *                      set for a destination with no provider address to ask, and one that carries no
 *                      encoder_configurations is not a ladder and arms nothing; doc_bytes is how a case tells a
 *                      read wrapper from an empty key). The
 *                      address is the switch of the feature (AGENTS 9.1), so this line answers why a card
 *                      offers a fetch, greys a placeholder, or refuses - without pressing anything.
 *                      custom='yes|no' import_row='shown|hidden|absent' import_file='..' import_state='..'
 *                      and doc_staged='none|usable|not-a-ladder' is the **ladder import** control of the
 *                      Tracks section - the provider-shaped JSON a person hands a destination that has no
 *                      provider to ask (StreamingDestinations::setMultitrackLadderDocument, the key the
 *                      session feeds as custom_config). custom= is the rule that owns the row
 *                      (isCustomEndpoint: the hand-typed server, never a built-in provider), import_row= is
 *                      the widget's own visibility, the middle two are what the person sees - the path field
 *                      and the verdict line that states the byte and rendition counts or the reason a file
 *                      was refused - and doc_staged= is the document as the **dialog** holds it, where the
 *                      doc= above is what the profile holds: the pair is what makes a staged import
 *                      measurable before Apply and is the same two-view rule as address=/staged= (AGENTS 9.1).
 *                      Assert these, not doc= alone, when the question is about the control (AGENTS 9.2).
 *                      renditions='n=5 new=3 shared=2 differ=0 rows=1080p60/ab12cd34+ 720p60/ef56ab12='
 *                      is what the last fetch staged as encoder defs (B2): the row count, how many defs it
 *                      added, how many named one that already existed, how many matched with a difference,
 *                      and per row the provider's row, the front of the def id and its state - '+' created
 *                      now, '=' an existing def named (including one another destination's fetch made, which
 *                      is the reuse the card has to state with its counts), '~' a match whose settings
 *                      differ. defpane:<name> answers the pool's own def count beside it.
 *                      api_known='yes|no' and tick='yes|no' sit beside golive='yes|no': the fact "this
 *                      destination has a ladder to ask for", the state the card's checkbox shows (whose
 *                      default is that fact), and the stored key's answer that the arming rule reads. All
 *                      three, because the tick's default moves the widget and not the stream: a card with no
 *                      ladder answers api_known='no' tick='no' golive='yes', and a case that scored one of
 *                      them cannot tell a truthful default from a behaviour change (t55 reads the triple).
 *                      size_auto='yes|no' fps_auto='yes|no' claim_size='1920x1080|(canvas)'
 *                      claim_fps='30000/1001|(session)' **claim_from='1280x720@60/1|(unstamped)'** and
 *                      **claim_state='auto|none|current|chosen|followed'**: the session recorded when the claim
 *                      was committed, and the card's judgement of it against live_canvas below. The two exist
 *                      because a claim can be a copy rather than a choice - un-ticking Auto leaves the field
 *                      showing the session, and committing it stores that canvas as the card's claim, which
 *                      then survives a [Video] section edited on disk. `followed` means the card repaired such
 *                      a copy on this pass (its reason is in the log), `chosen` means the number is the user's
 *                      and only the sentence under the row says it does not match (t88).
 *                      maxres_row='shown|hidden|absent'
 *                      maxres_auto='on|off|absent' maxres_field='3840x2160' maxres_fps_field='60' maxres_items='3840x2160|1920x1080|…'
 *                      maxres_fps_items='60|30|15|…' live_canvas='3840x2160@60/1'
 *                      maxres_info='…' are the parameter box's "Maximum Video Resolution" row: the engine's
 *                      two Auto flags and the claim behind them, read from the staged view Apply writes
 *                      out. `(canvas)` and `(session)` are the Auto state - nothing claimed, so the request
 *                      reports what runs. The provider sees the request body and not this line; the line is
 *                      the offline witness of the same two numbers (AGENTS 9.14), which is what lets a case
 *                      score the row without dialling a provider.
 *                      The two **lists** and the canvas they were built from ride beside the fields, because a
 *                      field that still shows an old number cannot tell a stale dropdown from a claim the user
 *                      typed - the report of 2026-12-07 was a 4K session whose Maximum Video Resolution still
 *                      stopped at 1280x720. A case scores the pair (t87): the list, and live_canvas.
 *                      auto_fetch='inflight|armed|idle' is this card's request timer: a ladder request on
 *                      the wire (the Fetch press and the card's own ask share the one flag), a re-armed
 *                      timer due, or nothing pending. preview='yes|no' says this dialog holds a fetched
 *                      document for the card, whoever asked it - the staged rows and the ladder line read
 *                      the same for a press and for the page's own ask, so a case that wants to know which
 *                      happened has to read this pair. asks='N' / last_ask='Nms' /
 *                      ask_held='same-question|floor|(none)' are this dialog's request ledger, and beside
 *                      them cache='hit|miss|expired|forced|(none)' cache_age='Nms' cache_entries='N' say what
 *                      the process-wide answer cache did (utility/GoLiveConfigCache.hpp): 'hit' means the
 *                      provider was NOT dialled because this app already holds its answer to this exact
 *                      claim, and cache_entries= counts what survives closing Settings - the number the
 *                      dialog-scoped ledger can never show, which is why the pair (asks= flat, preview='yes')
 *                      is the witness of the whole feature. Beside them post_btn= / response_btn= are
 *                      'shown|hidden|absent:en|dis' - the two body inspectors of round 105, read as widget
 *                      state (AGENTS 8 rule 2): they sit at the right end of the GoLive API section's header line,
 *                      hide with the Go-Live tick, and a disabled one carries the tooltip that names its
 *                      reason (the request needs an address, the response needs an answer). post_win= /
 *                      response_win= say whether that body's window is open **now**, which is the line that
 *                      separates "the button opened its window" from "the button did nothing": a case
 *                      clicks, reads this, then reads the text out of the named view.
 *   mtvbody:<id>       the request that card would send, built by the request's own builder
 *                      (constructGoLivePostForDestination) and censored by the logger's own censor
 *                      (censoredJson) - since round 105 through the same reader the inspector window on the
 *                      card asks (GoLiveBodyText), so a green here measures the bytes the user is handed:
 *                      body_bytes=, censored_bytes=, authentication_field='yes|no',
 *                      authentication_value='censored|exposed', address= and address_carries_key='yes|no'.
 *                      This is the AGENTS 9.3 witness that used to live in the info log line the round-103
 *                      logging change moved to debug: the credential is in the body, the address carries
 *                      none, and the value that reaches any log is CENSORED. The key is read to be compared
 *                      against and printed nowhere (AGENTS 8 rule 8). Nothing is sent - building a request
 *                      is a read, not a round trip.
 *   mtvcache[:show]    the answer cache: entries='N' (what the process holds) and ttl='Nms' (the window an
 *                      answer serves for) on one line.
 *   mtvcache:clear     forget every answer, so the next automatic ask of any card must dial.
 *   mtvcache:expire    age every stored answer past the window without deleting it: 'expired' becomes a
 *                      scoreable state instead of being indistinguishable from a miss. An answer the provider
 *                      sent 48 hours ago cannot be summoned by waiting for one, and a TTL read out of a config
 *                      file would be a setting nobody can see (AGENTS 9.1) - so this is the one surface that
 *                      reaches it, armed only by a step list; a normal session runs neither action.
 *
 *   net:<id>           the five RTMP socket options of one destination card, in the three views that have to
 *                      agree: base_bind=/base_family=/base_dyn=/base_optim=/base_pacing= (the profile's
 *                      [Output] values, what Settings > Advanced > Network edits), staged_* (what the open
 *                      dialog holds and Apply would write, which is what the engine reads when the card
 *                      overrides), and wire_bind=/wire_family=/wire_dyn=/wire_optim=/wire_pacing= read back
 *                      from obs_output_get_settings() of the connection that is up - the call the RTMP plugin
 *                      itself makes at connect time, so it is what the bytes will carry rather than what the
 *                      widget was asked for; wire='(no connection)' with no values when nothing is running.
 *                      source='card|profile' names the surface that decides, protocol='..' the endpoint the
 *                      staged model resolves, and override=/family=/bind=/dyn=/optim=/pacing= each field's own
 *                      'shown|hidden|absent[:en|:dis][:on|:off]' (a combo adds its current text, so a greyed
 *                      field is visibly a display and not an editor). rows='shown,hidden,…' is the five rows in
 *                      order; summary=/note= carry the two grey lines' **text always** and summary_shown=/
 *                      note_shown= say whether they are on screen - a collapsed card hides them by ancestry,
 *                      and swallowing the text there would hide the one thing the note is for (AGENTS 8 rule 3).
 *   defpane:<name>     what the pool pane that owns <name> sees - <name> may be either of its two lists
 *                      (`encoderDefsList` or `encoderDefsAudioList`), and the line answers which one asked
 *                      with kind=/list= beside videoRows=/audioRows=. It carries its current row, the def id
 *                      that row carries, whether the encoder pool resolves that id, the pool's def count and
 *                      first ids, how many items its detail layout holds with the first one's visibility, and
 *                      the reasons the pane computed for that def (alias, ladder_owned, ladder_row, override,
 *                      dedicated, override_cards, slots, cards, recorder, video, profile_track, track_mix,
 *                      track_vod, track_users, deletable). The def
 *                      detail's failure mode is invisible in a geometry dump - an empty-list hint with a row
 *                      selected reads the same for a dropped selection, an id the pool does not know, a
 *                      rebuild that addressed the other pane, and a layout that is not the column on screen -
 *                      and this line separates all four. The reasons block is there because the attribution
 *                      label shows ONE sentence and keeps the rest behind `encoderDefAttributionMore`
 *                      (AGENTS 9.18's height budget), so "what did the pane work out" has no label to read.
 *                      form_rows='Bitrate|Compression Level|…' is the property form's own rows in the words
 *                      the user reads them - the witness that a control this app does not offer (an audio
 *                      codec's sample rate, a lossless codec's bitrate, AGENTS 9.2) is really absent rather
 *                      than merely off screen; form_rows_hidden='…' prints the rows that exist but are not
 *                      visible, because a hidden row is a different answer from a removed one (AGENTS 8
 *                      rule 3) and a case that cannot tell them apart passes on the wrong one.
 *                      form_edited='yes|no' is the pane's own uncommitted-work flag: the dialog's Apply
 *                      stages exactly the panes that carry it (AGENTS 9.12), which is what makes "my edit is
 *                      in the model" a per-pane measurement instead of an inference from the file.
 *                      live{armed=yes|no size=1280x720|(none) fps=30/1|(none) scale='…' raw=yes|no} is the
 *                      **definition's** picture override as the staged model holds it - the struct the loader
 *                      parsed and the stored entry that a save writes. The sentence under a shape row is
 *                      restated from the widgets, so it proves a box moved; this proves the definition carries
 *                      the claim, which is what encoders.json and a session read (AGENTS 9.14). The pair
 *                      armed=/raw= separates "the write never landed" from "the entry holds it, the parse
 *                      dropped it".
 *   click:<name>[#n]   click the named button; #n = the n-th (0-based) widget of that name. The press is
 *                      QUEUED onto the next event-loop turn: a handler that opens a MODAL dialog (the name
 *                      prompt of "Add video encoder…") runs a nested loop inside click(), and a synchronous
 *                      press parks this step and every step after it inside that dialog with nothing left to
 *                      answer it. The note says "queued a click on".
 *   dialog:text=<value>  type <value> into the modal line-edit dialog that is up and accept it.
 *   dialog:accept / dialog:reject  answer the modal dialog without typing. The note prints the dialog's
 *                      WINDOW TITLE - which prompt a button opened, which is how "asks only for the name" is
 *                      scored - and the field's content before the write, which is the prefill.
 *   dialog:button=<text>  press the modal's button whose text matches (case-insensitive). This is the channel
 *                      a **Yes/No question** needs: QDialog::accept() answers a QMessageBox::question with
 *                      result 1, which is neither Yes (0x4000) nor No (0x10000), so a handler that compares
 *                      the answer against Yes takes its refusal branch and the probe silently measured the
 *                      refusal. The note and the miss both list the box's buttons, so a run names the prompt
 *                      it stood in front of.
 *   combo:<name>:<text>  select a combo entry by text (then by item data) and log it with the entry's
 *                      data - `data='obs_x265'` - so a dropdown that shows a human name is scored on the
 *                      value the model stores and not only on the words. An editable combo takes the
 *                      value as typed text instead (the note says `(typed)`, and the index moves to -1).
 *   combo:<name>        READ the combo's current entry: index, `data='..'` and `text='..'`. A gate compares
 *                      those across an edit elsewhere; the data is the field that tells two states apart
 *                      when their wording can match (a rendition picker's head entry summarises the whole
 *                      ladder, and only its data is empty).
 *   combo:<name>:#<i>   select by **position** instead of by value, for the lists whose item data is an id
 *                      the fixture cannot know - a provider's rendition is staged into the pool under a
 *                      generated uuid, so a gate that wants the 2160p60 rendition names slot `<i>` and is scored
 *                      on the `text=`/`data=` the note prints back. Out of range is a MISS, never index 0.
 *   check:<name>[:0|1] tick a checkbox (default 1)
 *   list:<name>        dump a QListWidget's items: text, check state (on/off/part) and the item's stored
 *                      data - the read a gate scores a checkable picker on
 *   list:<name>:<item>[=0]  tick (default) or untick one checkable item of a QListWidget, matching the text
 *                      as a case-insensitive substring with an exact match preferred - the way `combo:`
 *                      matches - so a gate need not know the locale's wording for a card name; the note
 *                      prints the item's data, because the label is a card's name and the value is its id.
 *                      A non-checkable filler item answers MISS.
 *   text:<name>:<value> write a line edit **and commit it** - the verb sends Return, so a field that stages
 *                      on editingFinished stages now (the note says it did)
 *   type:<name>:<value>  ... the same write **without the commit**: the fingers, not the Enter key. A typed
 *                      field arms its provider ask at the commit (round 110), so a gate that wants the
 *                      keystroke burst the user reported has to be able to type and ask nothing. A field
 *                      that says it carries a secret (Password echo, pregateSecret) reports its length
 *                      only (AGENTS 8 rule 8).
 *   focus:<name>       give the widget the keyboard. Does not activate the window (AGENTS 9.10: the harness
 *                      never takes the desk).
 *   unfocus:<name>     ... and take it back: a line edit whose text changed commits when the keyboard
 *                      leaves, which is the click outside a person makes to finish a stream key. The note
 *                      names the widget that holds the keyboard afterwards.
 *   spin:<name>:<value>  write a named spin box (QSpinBox/QDoubleSpinBox) through its own setter and report
 *                        "before -> after" with the box's display text and range; the wrong class answers one
 *                        MISS naming it (field: = a property-form row by label, text: = a line edit)

 *   field:<view>:<label>            read one row of a property form, by the label the user reads; the note
 *                                   ends with @0x<address> - the field widget's IDENTITY, which is how a
 *                                   gate separates a row that survived a restatement from one that was
 *                                   destroyed and rebuilt from the model (a rebuilt row prints the same
 *                                   staged value from a new address while the old widget lives on hidden,
 *                                   AGENTS 8 rule 3 - the card's per-keystroke bitrate defect of
 *                                   2026-12-16 is what t95 pins with it); when the
 *                                   row is a combo the note also carries choices='<index> of <count>:
 *                                   0:<entry>=<data> | ...' - the entries the encoder actually OFFERS (the
 *                                   "Color Format" row of a def form is that list, filtered by libobs from
 *                                   the encoder's get_video_info, so a capability claim is scored here)
 *   field:<view>:<label>=<value>    ... and write it (spin box, double spin box, check box, combo, line edit)
 *                      Why by label: the shared property form names only its container ("PropertiesContainer")
 *                      and its error label - the fields it builds from the plugin's obs_properties_t carry no
 *                      object name, so no naming verb can reach a definition's Bitrate box. The label is looked
 *                      for in the form's label column **and** beside its box, in the cells of a grouped row
 *                      (AddRowGroup: the color trio, whose label is the consumer's short word and whose tooltip is
 *                      the property's own description), whose widgets do carry names - <property>EncProp.
 *                      The match is **scored** - an exact label beats one that merely contains the word, a widget
 *                      on screen beats a hidden ghost - because a short word is a substring: `Space` means the
 *                      color trio's box, not x264's "x264 Options (separated by space)" line edit.
 *                      The write goes
 *                      through the widget's own setter, so the form's valueChanged -> ControlChanged -> Changed
 *                      chain fires the way a hand on the keyboard fires it, which is the path an "does my edit
 *                      survive" gate has to drive (the def pane's defect of 2026-11-24 died in exactly that
 *                      chain: every field snapped back as it was edited).
 *   json:<view>        the property form's stored values as the text its consumer reads them -
 *                      `obs_data_get_json(view->GetSettings())`, the exact buffer the def pane's Apply, a card's
 *                      track row and the profile page's encoder box stage from. The widget's shown text is NOT
 *                      this: a combo can display the new entry while the form's obs_data carries no item, and
 *                      the consumer that stages from the buffer then writes "no settings" - so a "my edit
 *                      snapped back" report is scored here, on the channel the writer reads, and not off the
 *                      box's text. The byte count rides beside the text because an empty object is the
 *                      interesting case and `{}` is easy to miss in a log line.
 *   size:<WxH>         resize the dialog, to reproduce a narrow window
 *   scroll:<px>        move the current page's outer vertical scrollbar by px (negative scrolls up)
 *   scrollh:<px>       ... the horizontal one
 *   geom[:<tag>]       dump every widget under what the user is looking at (see the verdicts below)
 *   pagegeom[:<tag>]   the same, rooted at the page widget, i.e. as laid out on screen
 *   find:<name>[:<tag>] dump one widget by object name, relative to the page
 *   layout:<name>[:<tag>] print a named widget's layout items in order - one line each:
 *                       "<tag> '<parent>' #<index> <class> '<objectName>' visible|HIDDEN", nested layouts and
 *                       a widget's own layout walked (the index counts within one parent). This is the
 *                       placement witness on a destination card: a collapsed card body freezes the rects of
 *                       the rows it hides, so "is X under Y" is not answerable from geom: there
 *   names[:<tag>]      list the object names in the current page (for writing a step script)
 *   data:<name>:<row>  log what a list row carries in Qt::UserRole (the def id a detail column resolves)
 *   label:<name>       log a named label/button/checkbox/group/combo UNTRUNCATED: text='<shown>'
 *                      full='<tooltip>' - the summary lines of a card elide in the middle and put their
 *                      whole line in the tooltip, so wording is scored off full=
 *                      enabled='yes|no' visible='yes|no' - the widget's own state, on the same line: a field
 *                      the user cannot reach is a field the user does not have (AGENTS 9.2), and click:
 *                      answers the question only by pressing, which is not an option for a button whose
 *                      press contacts a provider.
 *                      An empty label prints text='' - the state of a line that says nothing because nothing
 *                      went wrong (the fetch's status line). A widget that shows no text of its own answers
 *                      "(no text: a <class> shows no text of its own)", so "no text" never reads as "not a label".
 *                      A QToolButton answers with its text in the two text styles and with "(icon only:
 *                      text='…')" in ToolButtonIconOnly, where the string is the accessible name and not what
 *                      the user reads.
 *                      choices='<index> of <count>: 0:<entry>=<data> | 1:<entry>=<data> | ...' for a combo
 *                      box - the entries in the order the user reads them, with the current one named and
 *                      each entry's model value behind an '=': the ranking of a choice's
 *                      states and the text an entry carries (the endpoint list leading with the profile's
 *                      service, "no endpoint" last) are widget properties, and a case can only score them from
 *                      here. (n/a) for any other widget, so the line's shape stays stable.
 *                      checked='yes|no' for a check box - read, not pressed: the `check:` verb answers by
 *                      pressing, which for a gate is a write (it shows a field, takes focus, and on the way
 *                      back clears a value), so "the box of a card that owns nothing starts unticked" is
 *                      scored off this channel. (n/a) for any other widget.
 *   grab:<name>        write <dir>/<name>.png: the FULL content of the current page, off-screen rows included
 *   shot:<name>        write <dir>/<name>.png: the page as displayed (the scroll area, bar included)
 *   w:<name>:<file>    write <dir>/<file>.png: one named widget
 *   win:<name>         write <dir>/<name>.png: the whole dialog
 *   --- the verbs below are the family of UiProbeMainWindowVerbs: rooted at the MAIN WINDOW and not at this
 *       dialog, because the docks (scene tree, scene grid, mixer, stats) are children of OBSBasic and a
 *       dialog-rooted finder cannot see them at all. They are the whole vocabulary of the mainprobe@ arm, and
 *       the dialog's two halves dispatch to them too, so a settings case resolves them the same way it always
 *       did. Adding one means adding its name to that list - a branch that is not listed is unreachable, and
 *       the main-window arm answers MISS for it rather than measuring nothing.
 *   main:<name>[:<file>]
 *                      write <dir>/<file>.png: one named widget of the main window, rendered by QWidget::grab()
 *                      (a dock's whole content, rows the viewport hides included, whatever the window state is)
 *   maindock:<name>[:show|hide|toggle]
 *                      open or close a dock through QDockWidget::setVisible. NOT the way the Docks menu opens
 *                      one — see mainmenu, and prefer that for anything a person does. The distinction is the
 *                      whole reason both exist: a dock that populates itself on visibilityChanged is empty
 *                      until that signal fires, and the menu path never fires it (setupDockAction runs a
 *                      QSignalBlocker over the dock). This verb shows the dock and fills it; mainmenu shows it
 *                      and, if the population is bound to the wrong channel, leaves it blank
 *   mainmenu:<name>[:<tag>]
 *                      open or close a dock by triggering its toggleViewAction — the Docks menu's own path,
 *                      through setupDockAction (frontend/widgets/OBSBasic_Docks.cpp) and its QSignalBlocker.
 *                      The note prints `rows=` of the QListWidget inside the dock beside `visible=`, because
 *                      "the menu opened it" and "the menu opened it and it holds the scenes" are two facts,
 *                      and only the second is what the user sees. Measured 2026-12-10: the scene grid shipped
 *                      blank from the menu while a gate that drove maindock:show reported its rows — the two
 *                      verbs disagree, and the disagreement is the bug
 *   mainpick:<name>:<row>
 *                      select a row of a main-window list the way a click does, and print both sides of the
 *                      wiring: grid_current_row beside tree_current='<the scene the tree calls current>' - a
 *                      grid that highlights a cell while the program keeps the old scene is invisible from
 *                      either side alone (AGENTS 9.1: print both views, or the pair is plausible, not checked)
 *   mainclick:<name>[:<tag>]
 *                      press one command of the main window and print what the press met before it ran:
 *                      tag='<tag>' queued a press on button|action '<name>' enabled= visible= text=''. It prefers
 *                      the button of that name and falls back to the QAction, because a QToolBar makes its own
 *                      QToolButton per action and Qt gives that button no object name - so the addressable half
 *                      of a toolbar entry is the action (which is why every command this dock owns is a *named*
 *                      QAction, AGENTS 8 rule 4). The press is queued one turn, so a command that opens a modal
 *                      dialog (the Scene Grid dock's +, which asks for a name) leaves the script free to answer it
 *                      with dialog:text= on the next step.
 *   mainlabel:<name>[:<tag>]
 *                      widget/title/text/hook/enabled/visible of such a widget. title= is where "the dock has a
 *                      real name" is scored - a dock's windowTitle is a locale key, and a key missing from
 *                      en-US.ini reaches the screen verbatim (the scene grid dock read "Basic.Main.SceneGrid"
 *                      exactly so, with every grep of the .ui looking correct)
 *                      A toolbar gains one bracketed entry per visible action: [Label]{al= bl= ah= wh=} -
 *                      al=/bl= are the mean luminance (0..255) of the opaque pixels of the icon as the QAction
 *                      carries it and as the QToolButton paints it, ah=/wh= the theme hook (the "class" property
 *                      a `.icon-x` stylesheet rule matches) on those two objects, '-' when a role carries none.
 *                      This is the channel for "the button is black instead of white": OBS themes a glyph by a
 *                      stylesheet rule on the **class** property, and the pair of objects separates a hook that
 *                      sits on the action (which the style may never have read) from one on the button (which it
 *                      must). Bright means ~230-255 for the dark theme's white glyphs; ~0-40 is the black
 *                      resource SVG the form shipped, i.e. the theme never reached it.
 *   mainlist:<name>[:<tag>]
 *                      the rows of a main-window QListWidget beside the state that makes it a grid: rows, view,
 *                      uniform, movement, grid, cell, host, hook (the parent's "class" property, which is what
 *                      the theme's item rules hang off), selected_row, visible - then one line per row with its
 *                      text, its selection, its cell size and its rect. Equal cell widths across a row is how
 *                      the columns are read, and rows=N beside grid=WxH is what separates "empty dock" from
 *                      "populated but flowing like icons" from "populated and a grid"
 *   gridmode[:<tag>]   both halves of the scene grid's two views on one line: the widget's mode (all/manual),
 *                      rows, the manual list's length, **list=** that list's own order as names (resolved through
 *                      the tree), selected_row, drops (whether this widget can take a scene drag at all - the
 *                      resolver decides, the mode no longer does), then the two menu entries' check states and the
 *                      enablement of the three list edits and of the toolbar's two arrows (`up_enabled` /
 *                      `down_enabled`) - plus the hint line's visibility and text on a second note. Printed as a
 *                      **pair** on purpose: a mode that switched the rows and left the check marks behind is the
 *                      same defect as the collapsed section that kept painting its rows (AGENTS 9.19), and each
 *                      half asserted alone was green over that. `hint visible=no text=''` beside `mode=manual
 *                      manual=0` is a blank dock nobody explained
 *   gridmenu:<entry>[:<tag>]
 *                      press one entry of the grid's right-click menu by triggering the **QAction the menu
 *                      shows** - all | manual | add | remove | clear. Not the slot behind it: the menu is the
 *                      only surface a person has for either view, so the gate travels the click's own wire (the
 *                      reason mainmenu: exists beside maindock:). `enabled_before=` is printed as it was before
 *                      the press, because a press on an entry the user could not press measured nothing (AGENTS 8
 *                      rule 2)
 *   griddrag:<name>[+<name>...][:<tag>]
 *                      a scene drag from the tree to the grid, on the events themselves: the bytes come from the
 *                      tree's own model (`SceneTreeModel::mimeData()`), the offered actions from its
 *                      `supportedDragActions()`, and QDragEnterEvent/QDragMoveEvent/QDropEvent are posted at the
 *                      grid's viewport - so the producer, Qt's decision that the target may be entered at all,
 *                      the accept chain and the finishing action are all product code. (Its predecessor called
 *                      `HandleSceneDrop()` directly and was green over a drag that could not land: AGENTS 9.14's
 *                      defect in a test's clothes. A real `QDrag::exec()` is not usable here - its modal loop
 *                      parks the step chain, the trap a modal sets for `apply`.) Prints asked/carried, formats,
 *                      mime_text, actions, enter, move, **action=** (must be Copy: a finished MoveAction makes
 *                      the source delete the scenes it handed out), accepts, viewport_drops, drop_mode, mode,
 *                      manual, rows and **tree_rows=A->B**, whose equality is the same witness from the other side
 *   gridmove:<up|down>[+<cell name>][:<tag>]
 *                      press the Scene Grid dock's **own** arrow - `sceneGridUpAction` / `sceneGridDownAction`, the
 *                      two QActions of its toolbar - on the named cell or on the highlighted one. Prints the grid's
 *                      order and the tree's top-level order on either side of the press (`grid=A->B`, `tree=A->B`,
 *                      `moved=`, `tree_moved=`, `mode=`, `cells=A->B`, `manual=`, `tip=`), which is what lets a gate
 *                      assert the two orders are **independent**: this toolbar used to carry the tree's
 *                      `actionSceneUp`/`actionSceneDown`, so the arrows sitting under a grid with an order of its own
 *                      moved the *tree* (reported 2026-12-10). No direct-call fallback - a missing action answers
 *                      MISS, because which wire the button is wired to is the fact under test.
 *   scenegesture:<mode>[+<scene name>][:<tag>]   /   gridgesture:<mode>[+<cell name>][:<tag>]
 *                      one whole mouse gesture at one of the two scene surfaces - mode is click (press and
 *                      release on the subject), drag (press, a move past Qt's own drag distance, the rows moved by
 *                      the drag's own path **while the widget still believes the press is in flight**, then the
 *                      release) or right (a right-button press and release; the platform never sees a posted
 *                      event, so no modal menu opens). Prints `pending_mid=`, `drag_classified=`,
 *                      `pending_after=`, `current='A'->'B'`, `switched=`, the order around it (`list=` / `tree=`,
 *                      `order_moved=`), `via=` (widget for the grid's own drag chain, model for the tree's),
 *                      `enter=`/`drop_accepted=` and `menu_target=`.
 *                      The rule these pin down: a **short click activates** the scene, a **press that travels to
 *                      rearrange activates nothing**, and a **right-click activates nothing** - all three used to
 *                      switch the scene on the press, because QAbstractItemView sets the current item inside
 *                      mousePressEvent and the app follows the selection (a drag of the Scenes list put a scene on
 *                      air mid-rearrange, witness "User switched to scene"; the report of 2026-12-10). `switched=`
 *                      alone cannot tell a working guard from a dead wire, which is why the widget's own
 *                      `pending_mid=`/`drag_classified=` and the order's `order_moved=` are on the same line
 *                      (AGENTS 8 rule 2, 9.14). See ProbeSceneGestureStep.
 *   scenemove:<dir>[+<name>][:<tag>]
 *                      press one of the Scenes dock's Order commands - dir is up | down | top | bottom - on the
 *                      **QAction the menu carries** (`actionSceneUp` / `actionSceneDown`; scene order has **no
 *                      keyboard shortcut** in this build - the Edit > Order entries and the two dock toolbars are
 *                      the only surfaces that reach these two slots; **top and bottom have no QAction to press** - the scenes
 *                      dock builds those two into its context menu per popup, and `ui->actionMoveToTop` /
 *                      `actionMoveToBottom` belong to the **Sources** dock (they reorder a scene *item*), so they
 *                      are never touched here. Optionally naming the
 *                      scene to make current first so the step does not depend on a previous click. Prints the
 *                      tree's top-level order before and after beside **top_level=** (whether the moved scene sat
 *                      at the top level - the shape whose null `QStandardItem::parent()` crashed the app under
 *                      Move Down, crash 2026-12-10 17-42-10), `pos=A->B`, `moved=`, `rows=A->B` (the row
 *                      takeRow() lifted out must come back), `via=action|direct` (direct is the tree's own call - the only wire top/bottom have, and the fallback if a named action is ever renamed; `enabled_before=n/a` there) and `enabled_before=` (AGENTS 8
 *                      rule 2: a trigger on a greyed action measured nothing)
 *   sceneadd:<name>[+<folder path>][:<tag>]  /  folderadd:<name>[+<folder path>][:<tag>]  /  folderread:<folder path>[:<tag>]
 *                      create one scene / one folder through the **commands the Scenes dock's context menu
 *                      runs** (`OBSBasic::AddSceneWithDialog`, `SceneTree::AddFolder`) and read where the row
 *                      landed; `folderread` makes nothing and prints the same line, which is how a case reads a
 *                      folder again **after** a switch - the re-sort `MarkSceneActive` defers is what a
 *                      creation's last-used stamp has to survive. `sceneadd` hands the flow a name instead of answering the modal, so a step chain
 *                      cannot park inside the prompt; every check after the asking is the person's own path.
 *                      Prints `parent='`, **`present=`** (the creation's own verdict - a refused duplicate makes
 *                      nothing), **`row=`** (its position in that container, -1 when absent), `rows=A->B`,
 *                      **`top_rows=A->B`** (the top level beside it: a folder add must not leak there, and a
 *                      top-level add must still join its END), `sort=` (`none|az|za|lastused`), `expanded=` (can
 *                      the person see the row they just made?), `siblings=` and `current=`.
 *                      The rule these pin down (the report of 2026-12-11): a thing created **from a folder** goes
 *                      to the **front** of that folder when its order is "No Order" or "By Last Used" - and the
 *                      last-used half needs the creation to stamp the sort's own counter, or the next re-sort
 *                      drops the newest row to the bottom. An alphabetical folder is placed by its sort; the top
 *                      level keeps appending. A named folder that does not exist answers MISS - the product would
 *                      create the path, which is not something a fixture should lean on. See ProbeSceneAddStep;
 *                      gate: `t95-folder-new-item-placement`
 *   delay:<ms>         change the gap the remaining steps run at
 *   log:<text>         marker line, to align the log with the grabs
 *   close              click Cancel (drops staged edits, the dialog goes away)
 *   apply              click Apply (writes what the dialog staged: profile files and live state). Both
 *                      presses are QUEUED onto the next event-loop turn, the way `click:` is: Apply can open
 *                      a modal (a definition form with unstaged values is staged by Apply, and staging a
 *                      provider ladder row asks first), and a synchronous press parks the chain inside that
 *                      box with no later step left to answer it. Put a `delay:` after the step.
 *   changed[:<tag>]    the dialog's nine "this page has work to write" flags and the Apply button's own
 *                      enabled state, on one line: `general= outputs= audio= video= hotkeys= a11y=
 *                      appearance= advanced= destinations= apply_enabled=`. SaveSettings() dispatches on
 *                      exactly these flags, so a staged edit that never reaches the file is either a model
 *                      that did not change (read `defpane`'s `live{}` for that) or a page that changed the
 *                      model and left its flag down - and Apply is silent about which. A gate that presses
 *                      `apply` and then reads a file without this line is scoring an inference (AGENTS 9.14).
 *
 * A name may carry `#<n>` - the n-th (0-based) widget of that name in child order - on the verbs that name a
 * widget (click, combo, check, text, find, label, w, data). The Output page carries two encoder panes and one
 * expander per destination card, so a bare name reaches only the first match: `click:destinationExpander#1` is
 * how a step script opens the second card, which is the only way to see a second provider's ladder at all.
 *
 * A verb that asks for something that is not there logs "pregate-ui MISS: ..." and the step is skipped, so a
 * probe script that navigates to a widget the build does not have says so in the log instead of silently
 * grabbing the wrong thing - and t42 asserts that line never appears.
 */

#include "OBSBasicSettings.hpp"

#include <widgets/OBSBasic.hpp>

#include <utility/GoLiveAPI_CensoredJson.hpp>
#include <utility/GoLiveAPI_PostData.hpp>
#include <utility/GoLiveConfigCache.hpp>
#include <utility/MultitrackVideoOutput.hpp>
#include <utility/StreamDestinationRuntime.hpp> /* one destination's runtime, for the net verb's read-back */

#include <obs.hpp>
#include <properties-view.hpp>
#include <components/SceneTree.hpp>     /* the scene tree, for the main-window verbs' read of the selection */
#include <components/SceneGridList.hpp> /* the grid's own theme metrics, for mainlist's wanted= */
#include <components/SceneDragMime.hpp> /* the bytes a scene drag carries, for griddrag's assertion of them */

#include <nlohmann/json.hpp>

#include <QAbstractButton>
#include <QAbstractItemModel>  /* the tree's model, for griddrag's producer */
#include <QAbstractProxyModel> /* the search filter sits between the view and that model */
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDragEnterEvent> /* the three events griddrag posts at the grid's viewport */
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent> /* the Show event the top-level witness reads */
#include <QFormLayout>
#include <QHash> /* the per-widget Move/Resize tallies the headroom arrow step reads back */
#include <QGroupBox>
#include <QIcon>  /* the button's icon, for ProbeIconTone's read of what colour it paints in */
#include <QImage> /* the rendered pixmap as pixels, for the same read */
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent> /* the press/move/release scenegesture: and gridgesture: post at a viewport */
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView> /* the scene tree's view, for griddrag's read of its model */
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional> /* the model walk griddrag performs to find a name's index */

namespace {

/* The scroll area a widget lives in, walking up from it. */
QScrollArea *OuterScrollArea(QWidget *w)
{
	for (QWidget *p = w ? w->parentWidget() : nullptr; p; p = p->parentWidget())
		if (QScrollArea *area = qobject_cast<QScrollArea *>(p))
			return area;
	return nullptr;
}

/* The colour a button paints its icon with, as one number: the mean luminance (Rec. 601) of the opaque pixels
 * of the icon as rendered at the toolbar's 16 px. This is the channel for "the button is black instead of
 * white" - a complaint no grep of a .ui and no text-only dump can answer, and one that a screenshot answers only
 * off the display (AGENTS 8: read the widget, not the screen). The mechanism it measures is OBS's theme hooks:
 * a stylesheet rule `.icon-x { qproperty-icon: url(theme:Dark/x.svg); }` recolours a button by matching the
 * **class** property, so the read that separates a themed glyph from the monochrome resource SVG shipped in the
 * form is the rendered pixels of the two objects that can carry it - the QAction and the QToolButton. Both are
 * printed: an icon themed on the action and an icon themed on the button are different states, and only the pair
 * says which object the theme reached. */
QString ProbeIconTone(const QIcon &icon)
{
	if (icon.isNull())
		return QStringLiteral("(no icon)");

	const QPixmap pm = icon.pixmap(QSize(16, 16));
	if (pm.isNull())
		return QStringLiteral("(null pixmap)");

	const QImage img = pm.toImage().convertToFormat(QImage::Format_ARGB32);
	quint64 sum = 0;
	int opaque = 0;
	for (int y = 0; y < img.height(); ++y) {
		for (int x = 0; x < img.width(); ++x) {
			const QRgb p = img.pixel(x, y);
			if (qAlpha(p) < 128)
				continue;
			sum += quint64((qRed(p) * 299 + qGreen(p) * 587 + qBlue(p) * 114) / 1000);
			++opaque;
		}
	}
	if (opaque == 0)
		return QStringLiteral("(fully transparent)");
	return QString::number(sum / quint64(opaque));
}

/* The text a control shows the user. A stray fragment in a form - one label wrapped short of its row - is
 * only findable if the dump carries the text that produced it: a lone "S" says nothing, a lone "S" next to
 * "CPU Usage Preset (higher = less CPU)" says that label wrapped and its buddy column moved. */
QString ProbeText(QWidget *w)
{
	if (auto *l = qobject_cast<QLabel *>(w))
		return l->text();
	if (auto *b = qobject_cast<QPushButton *>(w))
		return b->text();
	if (auto *c = qobject_cast<QCheckBox *>(w))
		return c->text();
	if (auto *t = qobject_cast<QToolButton *>(w)) {
		/* A tool button carries text() like any button, and shows it in the two text styles; in
		 * ToolButtonIconOnly the string is the accessible name and not what the user reads, so the
		 * answer names which state is being read. The def pane's disclosure
		 * (`encoderDefAttributionMore`) is a text-only tool button, and its two states - "show the
		 * rest" against "show only the first" - are wording a case must be able to score: without this
		 * branch `label:` answered "(no text: a QToolButton shows no text of its own)" and the two
		 * assertions written against it read the tooltip and the click line, which is how a green run
		 * came to hide an unmeasured state (round 64). */
		if (t->toolButtonStyle() == Qt::ToolButtonIconOnly)
			return QStringLiteral("(icon only: text='%1')").arg(t->text());
		return t->text();
	}
	if (auto *g = qobject_cast<QGroupBox *>(w))
		return g->title();
	if (auto *e = qobject_cast<QLineEdit *>(w)) {
		/* Two ways a field says its content is a secret: Password echo mode (the state the user sees)
		 * and the `pregateSecret` property the frontend puts on a field that carries one (the identity
		 * that survives the user pressing Show). The second is what keeps a probe run clean: the value of
		 * a revealed field written into a log is the secret handed to everyone who reads it, and the
		 * harness collects logs, copies them beside the grabs, and quotes them in reports. A measurement
		 * that leaks what it measured is not a measurement. */
		if (e->echoMode() == QLineEdit::Password || e->property("pregateSecret").toBool())
			return QStringLiteral("(hidden: ") + QString::number(e->text().size()) +
			       QStringLiteral(" char(s), masked: the field carries a secret)");
		return e->text();
	}
	if (auto *pe = qobject_cast<QPlainTextEdit *>(w)) {
		/* The Go-Live body inspector's view (round 105). Its content is the request this app sends
		 * or the answer the provider gave, and the product marks this view with `pregateSecret`
		 * while its Reveal button is down - the same declaration the stream-key field carries, for
		 * the same reason: a probe run writes a log the harness collects, copies beside the grabs
		 * and quotes in reports, so printing an un-masked body would hand the stream key and the
		 * provider's publish key to everyone who reads it (AGENTS 8 rule 8, 9.3). Masked it is safe
		 * to print, and it is exactly what the censoring gate asserts on: the case pins the fixture's
		 * own key string by its **absence** from this line.
		 *
		 * Newlines become the two characters \n so one document stays one log line (a case greps
		 * it), and the text is capped: this probe's output is a log too, and the 199-line pretty
		 * response is the very thing this batch took out of the info log. The full length rides
		 * beside what is printed, so a truncated read is visible and not a silent one. */
		const QString body = pe->toPlainText();
		if (pe->property("pregateSecret").toBool())
			return QStringLiteral("(hidden: ") + QString::number(body.size()) +
			       QStringLiteral(" char(s), masked: the body is revealed on screen)");
		QString one = body;
		one.replace(QLatin1Char('\r'), QString());
		one.replace(QLatin1Char('\n'), QLatin1String("\\n"));
		one.replace(QLatin1Char('\t'), QLatin1String(" "));
		if (one.size() > 4000)
			one = one.left(4000) + QStringLiteral("\\n...(truncated)");
		return QStringLiteral("(plain text: %1 char(s)) %2").arg(body.size()).arg(one);
	}
	if (auto *cb = qobject_cast<QComboBox *>(w))
		return cb->currentText();
	/* A spin box shows a number with its prefix and suffix - "1280 px", "60". A named spin box on the
	 * settings surfaces (`streamKeyframeInterval` on the stream row, the multitrack rows'
	 * `destMtvAggregateBitrate_<id>` / `destMtvMaxTracks_<id>`) is a plain named spin box, and a case that
	 * scores "the field carries the number the user typed" has to read the box's own channel: without this
	 * branch `label:` answers "(no text: a QSpinBox shows no text of its own)", and a green run over that
	 * string measures nothing - the disclosure toggle's lesson of round 64, one widget class at a time
	 * (AGENTS 8 rule 2). The def pane's shape spin boxes became dropdowns in round 67, and the card's
	 * rescale family went with them in round 15. */
	if (auto *sb = qobject_cast<QSpinBox *>(w))
		return sb->text();
	if (auto *dsb = qobject_cast<QDoubleSpinBox *>(w))
		return dsb->text();
	/* Not one of the text controls, said in its own words: an empty label and a widget that shows no text
	 * at all must not answer with the same string. A case that reads "not a label" on a QLabel chases a
	 * defect that belongs to the probe, not to the page - and the fetch's status line is exactly that
	 * state: a label that says nothing because nothing went wrong. */
	return QStringLiteral("(no text: a %1 shows no text of its own)")
		.arg(QString::fromLatin1(w->metaObject()->className()));
}

/* A verb's trace line: what it did, so a probe run's log reads as a script trace beside the geometry dumps
 * and the grabs - which is how a case (t42) knows the navigation it asked for really happened. */
void ProbeNote(const QString &verb, const QString &what)
{
	blog(LOG_INFO, "pregate-ui %s: %s", qUtf8Printable(verb), qUtf8Printable(what));
}

/* A verb asked for something the build does not have. Logging it is the point: a probe script that navigates
 * to a renamed widget would otherwise grab the page next door and read as a pass. */
void ProbeMiss(const QString &step, const QString &what)
{
	blog(LOG_WARNING, "pregate-ui MISS: step '%s': %s", qUtf8Printable(step), qUtf8Printable(what));
}

/* layout:<name> - the child items of a named widget's layout, in the order the layout holds them, one log
 * line each: '#<index> <class> '<objectName>' visible|HIDDEN'.
 *
 * This is the witness of **placement** on the destination cards, and geometry is not. A card's section
 * collapses (DestinationSection hides its body widget), and a hidden widget keeps the rect it was last laid
 * out at: measured 2026-11-29, a row added directly after the box it follows reported a top 354 px below
 * that box, because the box's rect is the one its last open layout left behind - the same reason the
 * ladder's reveal is scored by layout and not by visibility. The item order is what the code says, and it
 * does not move when the user opens and closes a card.
 *
 * The walk is depth-bounded (MAX_DEPTH levels of nesting, counting a widget's own layout as one level):
 * enough for a card section, its body widget, and the rows of that body, and it keeps a page-wide call from
 * printing the dialog. Only widgets are indexed, so a case compares two indices and names the items between
 * them. */
/* Does this layout hold the widget at any depth? The owner: verb asks it of every top-level slot of a card
 * section's body: a row can sit inside a form layout the section holds, and ProbeLayoutOrder prints such a slot
 * as one "-- sub-layout" line without naming what is inside it - so "is this the last row of the section" has no
 * answer there. Depth-bounded like its neighbour, because the question is about a card, not a page. */
static bool ProbeLayoutHoldsWidget(QLayout *layout, const QWidget *target, int depth = 0)
{
	static constexpr int MAX_DEPTH = 4;
	if (!layout || depth > MAX_DEPTH)
		return false;

	for (int i = 0; i < layout->count(); i++) {
		/* Non-const for the same reason ProbeLayoutOrder gives: item->layout() and spacerItem() are
		 * non-const members, so a const item pointer cannot ask them anything (MSVC: C2662). */
		QLayoutItem *item = layout->itemAt(i);
		if (!item)
			continue;
		if (QWidget *w = item->widget()) {
			if (w == target || w->isAncestorOf(target))
				return true;
			if (ProbeLayoutHoldsWidget(w->layout(), target, depth + 1))
				return true;
		} else if (ProbeLayoutHoldsWidget(item->layout(), target, depth + 1)) {
			return true;
		}
	}
	return false;
}

static void ProbeLayoutOrder(const QLayout *layout, int depth, const QString &tag)
{
	static constexpr int MAX_DEPTH = 3;
	if (!layout || depth > MAX_DEPTH)
		return;

	/* The index counts **within one parent**, so two rows of one layout are neighbours by number. The walk
	 * descends into a widget's own layout (a card section's body is a plain QWidget whose layout holds the
	 * section's rows), and a single counter over the whole tree would put the children of the GoLive box
	 * between the box and the row that follows it - which makes "directly under" unanswerable. The parent's
	 * name rides on every line for the same reason: a case compares numbers of the same parent. */
	const QString parent =
		layout->parentWidget()
			? (layout->parentWidget()->objectName().isEmpty()
				   ? QString::fromLatin1(layout->parentWidget()->metaObject()->className())
				   : layout->parentWidget()->objectName())
			: QStringLiteral("(layout)");
	int k = 0;

	for (int i = 0; i < layout->count(); i++) {
		/* Not const: QLayoutItem::layout() and spacerItem() are non-const members, so a const item
		 * pointer cannot ask them anything (MSVC: C2662 on the this pointer). */
		QLayoutItem *item = layout->itemAt(i);
		if (!item)
			continue;
		if (QWidget *w = item->widget()) {
			ProbeNote("layout", tag + QStringLiteral(" '%1' #%2 %3 '%4' %5")
							    .arg(parent)
							    .arg(k++)
							    .arg(QString::fromLatin1(w->metaObject()->className()))
							    .arg(w->objectName().isEmpty() ? QStringLiteral("(unnamed)")
											   : w->objectName())
							    .arg(w->isVisible() ? QStringLiteral("visible")
										: QStringLiteral("HIDDEN")));
			/* A widget carries rows of its own: a card section's body is a plain QWidget whose
			 * layout holds the section's rows, so the placement a case asks about sits one level
			 * inside a widget item, not in a layout item. */
			if (depth < MAX_DEPTH && w->layout())
				ProbeLayoutOrder(w->layout(), depth + 1, tag);

		} else if (QLayout *sub = item->layout()) {
			ProbeNote("layout", tag + QStringLiteral(" '%1' #%2 -- sub-layout %3")
							    .arg(parent)
							    .arg(k++)
							    .arg(QString::fromLatin1(sub->metaObject()->className())));
			ProbeLayoutOrder(sub, depth + 1, tag);
		} else if (item->spacerItem()) {
			ProbeNote("layout", tag + QStringLiteral(" '%1' #%2 -- spacer").arg(parent).arg(k++));
		}
	}
}

/* A named widget of a given class under a root, or a MISS line naming what was looked for. The finders of every
 * widget-targeting verb share this, so a step script that points at a renamed widget reports it instead of
 * operating on nothing.
 *
 * The root is the settings dialog for the dialog verbs, and the main window for the `main*` verbs: the docks
 * (scene tree, scene grid, mixer) are children of OBSBasic, and a dialog-rooted search cannot see them at all.
 *
 * `<name>#<n>` addresses the n-th (0-based) widget of that name in child order. The Output page carries two
 * encoder panes and one expander per destination card, so "the first match" is a fixed address only where the
 * page has exactly one: without the index the second card's expander - and with it the second ladder of a
 * two-provider profile - cannot be reached at all. '#' is the marker because object names never carry one and
 * the two-field split of a verb (w:name:file, text:server:rtmp://x) must stay untouched. The count covers ALL
 * matches, hidden ghosts included, so a rebuild can shift an index: the note says when a hidden one answered. */
template<typename T> T *ProbeFind(QWidget *root, const QString &nameSpec, const QString &step)
{
	int want = -1;
	QString name = nameSpec;
	const qsizetype hash = name.indexOf(QLatin1Char('#'));
	if (hash >= 0) {
		bool numeric = false;
		want = name.mid(hash + 1).toInt(&numeric);
		if (!numeric || want < 0) {
			ProbeMiss(step, "'" + nameSpec + "': the part after '#' is not a 0-based index");
			return nullptr;
		}
		name = name.left(hash);
	}

	const QList<T *> found = root ? root->findChildren<T *>(name) : QList<T *>();
	if (want >= 0) {
		if (want >= found.size()) {
			ProbeMiss(step, "no widget #" + QString::number(want) + " named '" + name + "' (" +
						QString::number(found.size()) + " match(es) of this name)");
			return nullptr;
		}
		T *w = found.at(want);
		if (!w->isVisible())
			ProbeNote("find", "'" + nameSpec + "' (#" + QString::number(want) + " of " +
						  QString::number(found.size()) +
						  ") is hidden: reporting it, its geometry is the last one");
		return w;
	}
	for (T *w : found)
		if (w->isVisible())
			return w;
	if (!found.isEmpty()) {
		/* The only matches are hidden: a rebuild hides the widgets it replaces and Qt defers their
		 * deletion to the end of the dialog's modal exec() loop, so a name can match both the fresh
		 * widget and the doomed one - and the doomed one is first in the child order, being older.
		 * Say so, because its geometry is stale and its pixels are empty. */
		ProbeNote("find", "'" + name + "' has no visible match (" + QString::number(found.size()) +
					  " widget(s) of this name, the oldest first): reporting the hidden one");
		return found.first();
	}
	ProbeMiss(step, "no " + QString::fromUtf8(T::staticMetaObject.className()) + " named '" + name + "'");
	return nullptr;
}

/* The named-list lookup the list verbs share. It prefers the VISIBLE widget of that name: the Output page's
 * pool pane and the Recording tab's copy of it carry the same object name and the same rows, and a plain
 * findChild() answers in child order - in which the Recording tab's hidden list comes first. That is how
 * every "streaming" pick of a step script landed on the Recording pane's list, and how the streaming pane
 * came to be recorded as broken (its detail column keeps the empty-list hint) when no step had ever picked
 * in it. The unnamed form keeps the page-rooted search, which is already the visible page. */
static QListWidget *ProbeList(OBSBasicSettings *self, const QString &name, const QString &step)
{
	return ProbeFind<QListWidget>(self, name, step);
}

/* The main window, which the `main*` verbs search. A dock of the main window is not a child of this dialog, so
 * every dialog-rooted verb answers "no widget named 'sceneGrid'" for a dock that is sitting on screen: the four
 * verbs exist for that half of the UI, and the scene grid's gate
 * (test/pre-gate/cases/t89-scene-grid-dock.ps1) measures through them. Reaching it from inside the process is
 * the same reason it is reached for the Settings page at all - the geometry and the pixels come from the widget,
 * and a dock that is behind a modal dialog or a second monitor has no screenshot that shows it whole. */
static QWidget *ProbeMainWindow(const QString &step)
{
	OBSBasic *main = OBSBasic::Get();
	if (!main) {
		ProbeMiss(step, "the main window is not open in this process");
		return nullptr;
	}
	return main;
}

/* The two view properties that decide whether a QListWidget is a grid or a flow of icons, by name: a dump that
 * says view=ListMode uniform=no explains a wrong picture on its own, which is the whole point of the verb. */
static const char *ProbeViewModeName(QListView::ViewMode mode)
{
	switch (mode) {
	case QListView::ListMode:
		return "ListMode";
	case QListView::IconMode:
		return "IconMode";
	}
	return "unknown";
}

static const char *ProbeMovementName(QListView::Movement mode)
{
	switch (mode) {
	case QListView::Static:
		return "Static";
	case QListView::Free:
		return "Free";
	case QListView::Snap:
		return "Snap";
	}
	return "unknown";
}

/* The grid's **own** order, as names, in the order the widget holds them - the read both gridmode: and
 * gridmove: print, so the two verbs cannot hold two ideas of one list.
 *
 * The list is a list of UUIDs (a rename must not lose a cell), and the probe channel speaks names because names
 * are what a case can line up against a fixture - so each entry is resolved through the tree, the one scene list
 * the app owns (AGENTS 9.1: one read, one owner). An entry whose scene was deleted this session prints (gone)
 * rather than being skipped: it still holds a place in the order, and "(gone)" beside a moved neighbour is a
 * different fact from a row that vanished.
 *
 * Read from the widget's list and never from its cells: the rows are rebuilt on the next event-loop turn
 * (OBSBasic::ScheduleSceneGridSync), so a verb that pressed something and then read the cells would report the
 * state from before its own press - a green over a measurement that never happened (AGENTS 8 rule 2). */
static QString ProbeGridOrderText(SceneGridList *grid, SceneTree *tree, int cap)
{
	QStringList all;
	const QStringList uuids = grid->ManualSceneUuids();
	for (const QString &uuid : uuids) {
		QString found;
		if (!uuid.isEmpty()) {
			tree->EnumerateScenes([&found, &uuid](const QString &sceneName, obs_scene_t *scene) {
				if (!found.isEmpty() || !scene)
					return;
				obs_source_t *src = obs_scene_get_source(scene);
				const char *u = src ? obs_source_get_uuid(src) : nullptr;
				if (u && uuid == QString::fromUtf8(u))
					found = sceneName;
			});
		}
		all << (found.isEmpty() ? QStringLiteral("(gone)") : found);
	}

	if (all.isEmpty())
		return QStringLiteral("(none)");

	QString shown = all.mid(0, cap).join(QLatin1Char('|'));
	if (all.size() > cap)
		shown += QStringLiteral("...");
	return shown;
}

/* Deliver a mouse gesture to a viewport as the events Qt itself would deliver: a press, the moves a travelling
 * finger produces, and a release.
 *
 * Why hand-built events instead of QTest: the frontend links no QtTest, and this is the machinery the drag verbs
 * already use - griddrag: posts QDragEnterEvent/QDragMoveEvent/QDropEvent at the grid's viewport for exactly the
 * same reason. What runs is the widget's own event handler, not a method a test calls (AGENTS 9.14: measure the
 * wire that delivers, not the call that asks).
 *
 * Why the moves carry no button mask: a move with the button held is what makes QAbstractItemView call
 * startDrag(), and QDrag::exec() runs a modal event loop - a step chain that parks inside one has no later step
 * left to answer it, the trap griddrag: documents. The verdict the product code takes from a move reads the
 * *position* and not the button mask (PressGesture::NoteMove compares against
 * QApplication::startDragDistance(), the same number Qt's own drag-start uses), so a gesture is classified here
 * exactly as a hand would classify it. What the synthetic move cannot do is run Qt's drag - so the verb that
 * needs the rows to actually move completes the gesture with the drop path the widget itself answers, and prints
 * in via= which link ran.
 *
 * `between` runs after the last move and before the release - the window a real drag spends inside QDrag::exec(),
 * which is exactly where a step delivers the reorder so that the widget's own pending flag is up while the rows
 * move. That ordering is the fact under test: an activation that waits for the release is only correct if the
 * selection changes the move fires during the drag are covered by it too. */
static void ProbePostGesture(QWidget *target, const QPoint &pressAt, const QList<QPoint> &moves,
			     const QPoint &releaseAt, const std::function<void()> &between = {},
			     Qt::MouseButton button = Qt::LeftButton)
{
	auto post = [target](QEvent::Type type, const QPoint &at, Qt::MouseButton which, Qt::MouseButtons held) {
		QMouseEvent ev(type, at, at, which, held, Qt::NoModifier);
		QApplication::sendEvent(target, &ev);
	};

	post(QEvent::MouseButtonPress, pressAt, button, button);
	for (const QPoint &p : moves)
		post(QEvent::MouseMove, p, button, Qt::NoButton);
	if (between)
		between();
	post(QEvent::MouseButtonRelease, releaseAt, button, Qt::NoButton);
}

/* A point at least Qt's drag distance away from `from`, so a step that means "this finger travelled" cannot be
 * undone by a theme that draws its rows tighter than the system's threshold. */
static QPoint ProbeBeyondDragDistance(const QPoint &from, const QPoint &wanted)
{
	const int needed = QApplication::startDragDistance() + 4;
	QPoint at = wanted;
	if (qAbs(at.x() - from.x()) <= needed && qAbs(at.y() - from.y()) <= needed)
		at.ry() += (at.y() >= from.y()) ? needed : -needed;
	return at;
}

static QString ProbeSceneNameOf(obs_scene_t *scene)
{
	obs_source_t *src = scene ? obs_scene_get_source(scene) : nullptr;
	const char *name = src ? obs_source_get_name(src) : nullptr;
	return name ? QString::fromUtf8(name) : QStringLiteral("(none)");
}

/* scenegesture:<click|drag|right>[+<scene name>][:<tag>] and gridgesture:<same>[+<cell name>][:<tag>] - one
 * mouse gesture delivered to one of the two scene surfaces, and the answer to the question a screenshot cannot
 * answer: did this gesture make that scene the program scene?
 *
 * Both surfaces used to answer on the **press**: QAbstractItemView sets the current item inside
 * mousePressEvent, and the application follows the selection - so a scene dragged to another place in the list
 * was live before its drop landed (the report of 2026-12-10, whose witness is "User switched to scene" printed
 * by a rearrange of the Scenes list while a stream was up). The right button is the same defect wearing a
 * menu's clothes: opening a scene's menu cut the preview under the cursor.
 *
 * Each mode is a whole gesture. click = press and release on the subject. drag = press, a move past Qt's own
 * drag distance, the rows moved by the drag's own path while the widget still believes the press is in flight,
 * then the release. right = a right-button press and release on the subject; no menu opens, because the
 * ContextMenu request comes from the platform layer and a posted QMouseEvent never reaches it - which is what
 * makes the mode safe to run at all (a modal QMenu in a step chain is the trap `apply` documents).
 *
 * Every field is one link that can fail alone:
 *   pending_mid=        what the widget itself said between the press and the release. This is the proof the
 *                       press landed on something (a miss arms nothing) and that the mechanism, not luck, is
 *                       what kept the scene still.
 *   drag_classified=    the widget's own verdict on the move. Without it, a threshold that never fires and an
 *                       activation that was simply never wired both read switched=no.
 *   pending_after=      must be no: a release that leaves the flag up has locked the surfaces out of ever
 *                       activating again.
 *   current='A'->'B'    / switched=   the product rule, read off the tree's own scene - which is what OBSBasic
 *                       reads back from the signal it acts on.
 *   list= / tree=       / order_moved=  the order around the gesture, so that "nothing happened at all" cannot
 *                       be reported as "the rearrange worked and stayed quiet".
 *   enter= / drop_accepted=  the grid's own drag chain, answered by its dragEnterEvent/dropEvent.
 *   via=                who moved the rows. The grid answers its own events (widget). The tree's move is its
 *                       model's dropMimeData - the very call QTreeView makes - because a posted QDropEvent
 *                       carries no source and QAbstractItemView refuses an InternalMove drop it cannot
 *                       attribute to the view (read QDropEvent's public constructors: none takes a source).
 *   menu_target=        for right: the subject the context menu would take (SceneTree::SceneNameAt for the tree,
 *                       the cell under the point for the grid) - proof that refusing to activate costs the menu
 *                       nothing it needed. */
static void ProbeSceneGestureStep(const QString &verb, const QString &arg, const QString &arg2, const QString &step)
{
	QWidget *main = ProbeMainWindow(step);
	if (!main)
		return;
	SceneTree *tree = ProbeFind<SceneTree>(main, "scenes", step);
	if (!tree)
		return;

	const bool onGrid = (verb == QLatin1String("gridgesture"));
	const QStringList parts = arg.split(QLatin1Char('+'), Qt::SkipEmptyParts);
	const QString how = parts.value(0).toLower();
	const QString wanted = parts.value(1);
	const QString tag = arg2.isEmpty() ? how : arg2;
	const bool isClick = (how == QLatin1String("click"));
	const bool isDrag = (how == QLatin1String("drag"));
	const bool isRight = (how == QLatin1String("right"));
	if (!isClick && !isDrag && !isRight) {
		ProbeMiss(step, verb + ": unknown mode '" + how + "' (click|drag|right)");
		return;
	}

	QTreeView *view = tree->GetTreeView();
	SceneTreeView *sceneTreeView = qobject_cast<SceneTreeView *>(view);
	if (!view || (!onGrid && !sceneTreeView)) {
		ProbeMiss(step, verb + ": the Scenes dock has no tree view to post at");
		return;
	}
	SceneGridList *grid = nullptr;
	if (onGrid) {
		grid = ProbeFind<SceneGridList>(main, "sceneGrid", step);
		if (!grid)
			return;
	}
	QWidget *target = onGrid ? grid->viewport() : view->viewport();

	QString label;
	QString subjectUuid;
	QPoint pressAt;
	QPoint travelTo;
	QModelIndex subjectIndex; /* the tree's, in the view's (proxy) numbering */

	if (onGrid) {
		QListWidgetItem *cell = wanted.isEmpty() ? grid->currentItem() : nullptr;
		int at = grid->currentRow();
		if (!wanted.isEmpty()) {
			for (int i = 0; i < grid->count(); i++) {
				QListWidgetItem *row = grid->item(i);
				if (row && row->text() == wanted) {
					cell = row;
					at = i;
					break;
				}
			}
		}
		if (!cell) {
			ProbeMiss(step, "gridgesture: the grid has no cell named '" + wanted + "'");
			return;
		}
		const QRect here = grid->visualItemRect(cell);
		if (!here.isValid() || here.isEmpty()) {
			ProbeMiss(step, "gridgesture: the cell has no visible rect - is the Scene Grid dock shown?");
			return;
		}
		pressAt = here.center();
		QListWidgetItem *neighbour = nullptr;
		if (at + 1 < grid->count())
			neighbour = grid->item(at + 1);
		else if (at > 0)
			neighbour = grid->item(at - 1);
		/* The cell the finger travels to, and the drag's landing point. The theme's cell height covers the
		 * single-cell grid, where there is no neighbour to aim at: a drop below the only row means "to the
		 * end" (and GetGridItemHeight is the public face of the qproperty, the way mainlist: reads it). */
		travelTo = neighbour ? grid->visualItemRect(neighbour).center()
				     : QPoint(pressAt.x(), pressAt.y() + grid->GetGridItemHeight());
		label = cell->text();
		subjectUuid = cell->data(GridSceneUuidRole).toString();
	} else {
		QAbstractItemModel *vm = view->model();
		std::function<QModelIndex(const QModelIndex &)> walk = [&](const QModelIndex &parent) -> QModelIndex {
			const qsizetype n = vm->rowCount(parent);
			for (qsizetype i = 0; i < n; ++i) {
				const QModelIndex child = vm->index(int(i), 0, parent);
				if (child.data(Qt::DisplayRole).toString() == wanted)
					return child;
				const QModelIndex deep = walk(child);
				if (deep.isValid())
					return deep;
			}
			return {};
		};
		/* Walked, not looked up at one level: a scene inside a folder is as clickable as one at the root,
		 * and a verb that could only reach the root would quietly measure nothing for the folded half of a
		 * person's list. */
		subjectIndex = wanted.isEmpty() ? view->currentIndex() : walk(QModelIndex());
		if (!subjectIndex.isValid()) {
			ProbeMiss(step, "scenegesture: the tree has no row named '" + wanted + "'");
			return;
		}
		const QRect here = view->visualRect(subjectIndex);
		if (here.isEmpty()) {
			ProbeMiss(step, "scenegesture: the row has no visible rect - folded away, or filtered out");
			return;
		}
		pressAt = here.center();
		const QModelIndex par = subjectIndex.parent();
		const qsizetype siblings = vm->rowCount(par);
		QModelIndex sibling;
		if (subjectIndex.row() + 1 < siblings)
			sibling = vm->index(subjectIndex.row() + 1, 0, par);
		else if (subjectIndex.row() > 0)
			sibling = vm->index(subjectIndex.row() - 1, 0, par);
		travelTo = sibling.isValid() ? view->visualRect(sibling).center()
					     : QPoint(pressAt.x(), pressAt.y() + here.height() * 2);
		label = subjectIndex.data(Qt::DisplayRole).toString();
	}

	auto pendingNow = [&]() {
		return onGrid ? grid->ActivationPending() : sceneTreeView->ActivationPending();
	};
	auto dragNow = [&]() {
		return onGrid ? grid->ActivationWasDrag() : sceneTreeView->ActivationWasDrag();
	};
	/* The same verdict read after the release, from the value the widget kept: which moment produced it is not
	 * the step's business - that a rearrange was classified IS. */
	auto dragFinal = [&]() {
		return onGrid ? grid->ActivationLastWasDrag() : sceneTreeView->ActivationLastWasDrag();
	};

	const QString currentBefore = ProbeSceneNameOf(tree->GetCurrentScene());

	/* The two orders the gesture is supposed to leave one of them standing: this surface's own, and (for the
	 * grid) nothing else is touched. Read the way gridmove: reads them, so one run cannot disagree with
	 * itself about what "the order" means. */
	QAbstractItemModel *vm = view->model();
	auto topOrder = [vm](int cap) {
		if (!vm)
			return QStringLiteral("(no view model)");
		QStringList all;
		const qsizetype n = vm->rowCount();
		for (qsizetype i = 0; i < n; ++i)
			all << vm->index(int(i), 0).data(Qt::DisplayRole).toString();
		QString shown = all.mid(0, cap).join(QLatin1Char('|'));
		if (n > cap)
			shown += QStringLiteral("...");
		return shown;
	};
	const QString treeBefore = topOrder(8);
	const QString gridBefore = grid ? ProbeGridOrderText(grid, tree, 8) : QString();

	bool pendingMid = false;
	bool classifiedMid = false;
	bool entered = false;
	bool dropAccepted = false;
	QString via = QStringLiteral("n/a");
	QString widgetTarget; /* what the widget itself says it armed, read mid-gesture */

	/* What a real drag would do inside its modal loop, performed here so the rows genuinely move while the
	 * widget still believes the press is in flight. That ordering is the whole measurement: an activation that
	 * waits for the release is only correct if the selection changes the move itself fires are covered too. */
	auto performReorder = [&]() {
		if (onGrid) {
			via = QStringLiteral("widget");
			QMimeData *mime = grid->BuildCellMime(subjectUuid);
			QDragEnterEvent enter(travelTo, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grid->viewport(), &enter);
			entered = enter.isAccepted();
			QDragMoveEvent move(travelTo, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grid->viewport(), &move);
			QDropEvent drop(travelTo, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grid->viewport(), &drop);
			dropAccepted = drop.isAccepted();
			delete mime;
			return;
		}

		via = QStringLiteral("model");
		QAbstractProxyModel *proxy = qobject_cast<QAbstractProxyModel *>(vm);
		SceneTreeModel *model = qobject_cast<SceneTreeModel *>(proxy ? proxy->sourceModel() : vm);
		if (!model) {
			via = QStringLiteral("(no scene model)");
			return;
		}
		/* The producer is the model's own mimeData() (the pointer blob and the names format a real drag
		 * carries) and the consumer its own dropMimeData() - the pair QTreeView::dropEvent drives.
		 *
		 * newRow is the position **before which** the row lands, so dropping onto the next row down - what the
		 * gesture's travelTo says - is newRow = row + 2: row + 1 is the dragged row's own place and Qt moves it
		 * nowhere (measured 2026-12-10: the first version read order_moved=no while dropMimeData answered yes,
		 * which is precisely a drag that reports success and rearranges nothing). The last row has no next row
		 * to drop onto, so it goes above its previous neighbour instead - a change either way, which is what
		 * lets the case assert order_moved=yes instead of watching a no-op. */
		const QModelIndex src = proxy ? proxy->mapToSource(subjectIndex) : subjectIndex;
		const QModelIndex srcParent = src.parent();
		const qsizetype siblings = model->rowCount(srcParent);
		qsizetype to = src.row() + 2;
		if (to > siblings)
			to = (src.row() > 0) ? (src.row() - 1) : 1;
		QModelIndexList moving;
		moving << src;
		QMimeData *mime = model->mimeData(moving);
		dropAccepted = model->dropMimeData(mime, Qt::MoveAction, int(to), 0, srcParent);
		delete mime;
	};

	auto snapshot = [&]() {
		pendingMid = pendingNow();
		classifiedMid = dragNow();
		/* The widget's own answer to "which cell/row did you arm", read while the gesture is still open:
		 * `subject=` above is the name THIS step asked for, and target_match= is the proof the press landed on
		 * the thing the step meant - a gesture that quietly hit its neighbour would otherwise score the wrong
		 * row and still print a clean switched= (AGENTS 8 rule 2: a green over a channel the widget does not
		 * answer on measures nothing). */
		if (onGrid) {
			widgetTarget = grid->ActivationTarget();
		} else {
			const QPersistentModelIndex armed = sceneTreeView->ActivationTarget();
			widgetTarget = armed.isValid() ? QModelIndex(armed).data(Qt::DisplayRole).toString()
						       : QString();
		}
		if (isDrag)
			performReorder();
	};

	const QList<QPoint> moves = isDrag ? QList<QPoint>{ProbeBeyondDragDistance(pressAt, travelTo)}
					   : QList<QPoint>{};
	if (isRight)
		ProbePostGesture(target, pressAt, moves, pressAt, snapshot, Qt::RightButton);
	else
		ProbePostGesture(target, pressAt, moves, isDrag ? travelTo : pressAt, snapshot);

	const QString currentAfter = ProbeSceneNameOf(tree->GetCurrentScene());
	const QString treeAfter = topOrder(8);
	const QString gridAfter = grid ? ProbeGridOrderText(grid, tree, 8) : QString();
	/* Read after the release: a flag still up here means the release never closed the gesture, which locks
	 * the surface out of ever activating again - the failure a "nothing switched" run would otherwise hide. */
	const bool pendingAfter = pendingNow();
	const bool classifiedFinal = dragFinal();

	QString menuTarget;
	if (isRight) {
		if (onGrid) {
			const QListWidgetItem *under = grid->itemAt(pressAt);
			menuTarget = under ? under->text() : QStringLiteral("(none)");
		} else {
			menuTarget = tree->SceneNameAt(pressAt);
			if (menuTarget.isEmpty())
				menuTarget = QStringLiteral("(none)");
		}
	}

	ProbeNote(verb,
		  "tag='" + tag + "' surface=" + (onGrid ? QStringLiteral("grid") : QStringLiteral("tree")) +
			  " mode=" + how + " subject='" + label + "'" +
			  /* The widget's own armed subject beside the one the step asked for (the grid speaks a
			   * UUID there, the tree a name): a gesture that quietly landed on a neighbour would
			   * otherwise score a clean answer about the wrong row (AGENTS 8 rule 2). */
			  " widget_target='" + (isRight ? QString() : widgetTarget) + "'" + " target_match=" +
			  (isRight ? QStringLiteral("n/a")
				   : ((onGrid ? (widgetTarget == subjectUuid) : (widgetTarget == label))
					      ? QStringLiteral("yes")
					      : QStringLiteral("no"))) +
			  " pending_mid=" + (pendingMid ? QStringLiteral("yes") : QStringLiteral("no")) +
			  " drag_classified=" +
			  (isDrag ? ((classifiedMid || classifiedFinal) ? QStringLiteral("yes") : QStringLiteral("no"))
				  : QStringLiteral("n/a")) +
			  " pending_after=" + (pendingAfter ? QStringLiteral("yes") : QStringLiteral("no")) +
			  " current='" + currentBefore + "'->'" + currentAfter + "'" + " switched=" +
			  (currentBefore != currentAfter ? QStringLiteral("yes") : QStringLiteral("no")) +
			  (onGrid ? (" list=" + gridBefore + "->" + gridAfter +
				     " cells=" + QString::number(grid->count()))
				  : (" tree=" + treeBefore + "->" + treeAfter)) +
			  " order_moved=" +
			  ((onGrid ? (gridBefore != gridAfter) : (treeBefore != treeAfter)) ? QStringLiteral("yes")
											    : QStringLiteral("no")) +
			  " via=" + via +
			  (isDrag ? (" enter=" + (entered ? QStringLiteral("yes") : QStringLiteral("no")) +
				     " drop_accepted=" + (dropAccepted ? QStringLiteral("yes") : QStringLiteral("no")))
				  : QString()) +
			  (isRight ? (" menu_target='" + menuTarget + "'") : QString()));
}

/* One widget's line of a geometry dump, relative to rel (the root of the dump, or the page for `find:`).
 * The fields are the verdicts: see DumpUiGeometry for what WIDE, BELOW and HIDDEN stand for. DISABLED is the
 * widget's own enable state, and it is here because a rule that SHUTS a control (the downscale filter of a
 * rendition made at the canvas, AGENTS 9.14) otherwise has no channel at all: count=1 and the sentence prove
 * what the box shows, not that the person cannot open it - which is 8 rule 2's green over a channel the widget
 * never answered on. */
void LogGeomLine(QWidget *w, QWidget *rel, const QString &tag)
{
	const QPoint at = w->mapTo(rel, QPoint(0, 0));
	const int right = at.x() + w->width();
	const int bottom = at.y() + w->height();
	blog(LOG_INFO,
	     "pregate-ui GEOM %s | %-24s %-30s geo=(%4d,%4d %4dx%4d) r=%4d b=%4d | minHint=(%4d,%4d) "
	     "hint=(%4d,%4d) min=(%4d,%4d) max=(%4d,%4d)%s%s%s%s text='%38.38s'",
	     qUtf8Printable(tag), w->metaObject()->className(), qUtf8Printable(w->objectName()), at.x(), at.y(),
	     w->width(), w->height(), right, bottom, w->minimumSizeHint().width(), w->minimumSizeHint().height(),
	     w->sizeHint().width(), w->sizeHint().height(), w->minimumWidth(), w->minimumHeight(), w->maximumWidth(),
	     w->maximumHeight(), w->isVisible() ? "" : " HIDDEN",
	     (w->isVisible() && right > rel->width()) ? " WIDE" : "",
	     (w->isVisible() && bottom > rel->height()) ? " BELOW" : "", w->isEnabled() ? "" : " DISABLED",
	     qUtf8Printable(ProbeText(w)));
}

/* Settings pages by name, so a step script survives a page-index change. Keep in step with the Pages enum
 * (OBSBasicSettings.hpp) and the rows of ui->listWidget. */
int ProbePageIndex(const QString &name)
{
	static constexpr std::array<const char *, 8> names{"general", "appearance", "output", "audio",
							   "video",   "hotkeys",    "a11y",   "advanced"};
	const QString stem = name.section(QLatin1Char('-'), 0, 0); // "outputPage" and friends, as in the .ui
	for (size_t i = 0; i < names.size(); i++)
		if (stem.compare(QLatin1String(names[i]), Qt::CaseInsensitive) == 0)
			return int(i);
	return -1;
}

} // namespace

/* The content the user is looking at: the current settings page, descended through its tab widgets and into
 * the content widget of its outer scroll area, so a grab of it carries the rows the viewport hides and a
 * geometry dump lists the widgets the page laid out. findChildren is depth-first, so the page's own scroll
 * area is found before a properties view's inner one - which is the order this needs. */
QWidget *OBSBasicSettings::UiProbeRoot()
{
	QWidget *root = ui->settingsPages ? ui->settingsPages->currentWidget() : nullptr;
	if (!root)
		return nullptr;

	while (QTabWidget *tabs = root->findChild<QTabWidget *>()) {
		QWidget *page = tabs->currentWidget();
		if (!page || page == root)
			break;
		root = page;
	}

	for (QScrollArea *area : root->findChildren<QScrollArea *>()) {
		QWidget *content = area->widget();
		if (content && content->height() > root->height())
			return content;
	}
	return root;
}

/* Every widget under root, in the order Qt owns it, with the numbers that explain a layout defect:
 *
 *   geo=(x,y WxH) r=right b=bottom   position relative to root, and the two edges that decide clipping
 *   minHint/hint                     what the widget's own layout items ask for
 *   min/max                          what the widget was constrained to
 *   HIDDEN                           not visible, so the geometry it reports is stale by construction -
 *                                    which is how a widget left behind by a rebuild shows up
 *   WIDE                             visible and wider than root: clipped at the dialog edge, the defect
 *                                    class the encoder-pool pane had (the action buttons, the list and a
 *                                    properties view together forced the tab wider than the dialog)
 *   BELOW                            visible and past root's bottom edge: below the fold, which is what the
 *                                    encoder detail pane was - laid out under the list, off-screen
 *
 * One line per widget, all of them under the same tag, so a probe run is machine-checkable (t42 greps WIDE,
 * BELOW and MISS) and greppable by hand. */
void OBSBasicSettings::DumpUiGeometry(QWidget *root, const QString &tag)
{
	if (!root) {
		blog(LOG_WARNING, "pregate-ui MISS: geom '%s' has no root widget", qUtf8Printable(tag));
		return;
	}

	blog(LOG_INFO, "pregate-ui GEOM %s: dialog=%dx%d root=%s(%s) %dx%d", qUtf8Printable(tag), width(), height(),
	     root->metaObject()->className(), qUtf8Printable(root->objectName()), root->width(), root->height());

	QList<QWidget *> widgets;
	widgets << root;
	widgets << root->findChildren<QWidget *>();

	for (QWidget *w : widgets)
		LogGeomLine(w, root, tag);
}

/* Write one grab and log what produced it: the widget class, its size in device pixels, the file. The size
 * line is what a tall page's grab is read against, since the driver scales the PNG and the probe does not.
 *
 * A free function, not a member: it reads its target, its directory and its name from its arguments and nothing
 * from the dialog - and the main-window arm writes grabs too, so a member here would mean a step chain that
 * paints a dock's pixels needs a settings page to exist (which is the dependency this whole file just cut). */
static void SaveUiGrab(QWidget *target, const QString &dir, const QString &name, const QString &verb)
{
	if (!target) {
		ProbeMiss(verb, "the '" + verb + "' verb has no target widget");
		return;
	}

	const QString file = dir + QLatin1Char('/') + name + QLatin1String(".png");
	const QPixmap shot = target->grab();
	if (!shot.save(file)) {
		ProbeMiss(verb, "could not write " + file);
		return;
	}
	ProbeNote(verb, "wrote " + file + " (" + QString::number(shot.width()) + "x" + QString::number(shot.height()) +
				" px from " + target->metaObject()->className() + " '" + target->objectName() + "')");
}

/* Move the dialog the way a user does, and say what the move did. Every step goes through the real widget -
 * setCurrentRow, setCurrentIndex, click() - so a page that only repaints through a signal chain (the encoder
 * detail column, a destination card, the tracks section) rebuilds exactly as it does under a hand, which is
 * what makes the ghost-widget class of defect visible: a rebuild that leaves the previous run's widgets
 * behind shows up in the very next geom dump as visible widgets at stale geometry. */
void OBSBasicSettings::UiProbeNavigate(const QString &verb, const QString &arg, const QString &arg2,
				       const QString &step, QWidget *root)
{
	QWidget *page = ui->settingsPages ? ui->settingsPages->currentWidget() : nullptr;

	if (verb == "page") {
		int at = ProbePageIndex(arg);
		if (at < 0) {
			bool numeric = false;
			at = arg.toInt(&numeric);
			if (!numeric) {
				ProbeMiss(step, "'" + arg +
							"' is not a settings page (an index, or general/"
							"appearance/output/audio/video/hotkeys/a11y/advanced)");
				return;
			}
		}
		if (!ui->listWidget || at < 0 || at >= ui->listWidget->count()) {
			ProbeMiss(step, "page " + QString::number(at) + " is not a row of the settings list (" +
						QString::number(ui->listWidget ? ui->listWidget->count() : 0) +
						" rows)");
			return;
		}
		ui->listWidget->setCurrentRow(at);
		QWidget *now = ui->settingsPages->currentWidget();
		ProbeNote(verb, "page " + QString::number(at) + " = '" +
					(now ? now->objectName() : QStringLiteral("?")) + "'");
	} else if (verb == "tab") {
		QTabWidget *tabs = page ? page->findChild<QTabWidget *>() : nullptr;
		bool ok = false;
		const int at = arg.toInt(&ok);
		if (!tabs) {
			ProbeMiss(step, "the page has no QTabWidget");
			return;
		}
		if (!ok || at < 0 || at >= tabs->count()) {
			ProbeMiss(step, "tab '" + arg + "' is not a tab of '" + tabs->objectName() + "' (" +
						QString::number(tabs->count()) + " tabs)");
			return;
		}
		/* A hidden tab is a MISS, never a switch: setCurrentIndex() lands on the page whatever the tab bar
		 * shows, so without this a case measuring a hidden tab reports a note and a green over a surface the
		 * user cannot reach - the shape AGENTS 8 rule 2 is about. The Output page's Audio tab is hidden that
		 * way while its bitrates live in the encoder definitions. */
		if (!tabs->isTabVisible(at)) {
			ProbeMiss(step, "tab '" + arg + "' of '" + tabs->objectName() +
						"' is hidden - there is nothing on it to measure");
			return;
		}
		tabs->setCurrentIndex(at);
		ProbeNote(verb,
			  "tab " + QString::number(at) + " of '" + tabs->objectName() + "' = '" +
				  (tabs->currentWidget() ? tabs->currentWidget()->objectName() : QStringLiteral("?")) +
				  "'");
	} else if (verb == "pick") {
		/* pick:<row> takes the first list of the page; pick:<name>:<row> the named one, which is how a
		 * step script survives a second list appearing on the same page. */
		const QString rowText = arg2.isEmpty() ? arg : arg2;
		QListWidget *list = arg2.isEmpty() ? (root ? root->findChild<QListWidget *>() : nullptr)
						   : ProbeList(this, arg, step);
		bool ok = false;
		const int row = rowText.toInt(&ok);
		if (!list) {
			ProbeMiss(step, arg2.isEmpty() ? "the page has no QListWidget"
						       : "no QListWidget named '" + arg + "' in this dialog");
			return;
		}
		if (!ok || row < 0 || row >= int(list->count())) {
			ProbeMiss(step, "row '" + rowText + "' of '" + list->objectName() + "' (" +
						QString::number(list->count()) + " rows)");
			return;
		}
		list->setCurrentRow(row);
		list->setFocus();
		const QString text = list->item(row) ? list->item(row)->text() : QString();
		ProbeNote(verb, "'" + list->objectName() + "' row " + QString::number(row) + " of " +
					QString::number(list->count()) + ": '" + text + "'");
	} else if (verb == "row") {
		/* The selection as it stands, which is what a rebuild can silently drop: a pane that rebuilt its
		 * list without re-selecting shows the empty state in its detail column, and this is the line that
		 * says so (the geometry dump alone cannot tell a dropped selection from a missing widget).
		 * row:<name> names the list, row:<name>:<tag> tags the note so the same query can be run twice in
		 * one script (immediate and late) and the two answers stay apart in the log. */
		QListWidget *list = arg.isEmpty() ? (root ? root->findChild<QListWidget *>() : nullptr)
						  : ProbeList(this, arg, step);
		if (!list) {
			ProbeMiss(step, arg.isEmpty() ? "the page has no QListWidget"
						      : "no QListWidget named '" + arg + "' in this dialog");
			return;
		}
		const int cur = list->currentRow();
		const QString label = (cur >= 0 && cur < int(list->count()) && list->item(cur))
					      ? list->item(cur)->text()
					      : QStringLiteral("(no row selected)");
		const QString tag = arg2.isEmpty() ? QStringLiteral("row") : arg2;
		ProbeNote(tag, "'" + list->objectName() + "' current row " + QString::number(cur) + " of " +
				       QString::number(list->count()) + ": '" + label + "'");
	}
}

/* The text a property row is addressed by. OBSPropertiesView hands the LabelRole slot a bare QLabel for a
 * plain row, and a **container** (the label beside its help icon) for a row that carries a long description
 * - so a walk that only accepts a QLabel at LabelRole sees the plain rows and reports the described ones as
 * absent. Measured 2026-12-09 over the audio encoder form: FLAC's three described knobs were in the property
 * list (the plugin's own census said so) while `form_rows=` and `field:` both denied they existed, and the
 * four undescribed ones read fine. Reach into the slot for the label it holds. */
static QString ProbeRowLabelText(const QWidget *slot)
{
	if (!slot)
		return QString();

	if (const auto *lab = qobject_cast<const QLabel *>(slot)) {
		const QString direct = lab->text().remove(QChar('&'));
		if (!direct.isEmpty())
			return direct;
	}

	/* A described row's container holds TWO QLabels: the words, and the help `IconLabel` - a QLabel
	 * subclass with an icon and no text at all. findChild() hands them over in creation order, which is
	 * not a contract to lean on, and the textless one answering makes the row look absent (measured
	 * 2026-12-09: the fix that reached for a child label still denied FLAC's three described knobs).
	 * Take the label that has words. */
	for (const QLabel *lab : slot->findChildren<const QLabel *>()) {
		const QString text = lab->text().remove(QChar('&'));
		if (!text.isEmpty())
			return text;
	}

	return QString();
}

/* A property form's field for one of its rows, found by the row's visible label. The shared property form
 * (shared/properties-view/properties-view.cpp) names only its container and its error label, so the plugin's
 * fields - a definition's Bitrate box, its rate control, its keyframe interval - carry no object name and no
 * naming verb can reach them. The label is what the user reads, and QFormLayout hands it over row by row, so
 * this addresses the same row the person on the screen is pointing at. Group boxes nest their own forms, and
 * findChildren covers them. */
/* Score every candidate and take the best: an exact label beats a label that merely contains the word, and a
 * widget on screen beats a hidden ghost of a previous build (AGENTS 8 rule 3 - a rebuilt widget is hidden, not
 * gone). Substring-only matching is what sent `field:encoderDefView:Space=sRGB` into x264's "x264 Options
 * (separated by space)" line edit: that label contains the word, while the row the person means - the color
 * trio's cell, labelled exactly "Space" - states it. */
static QWidget *ProbeFormRowField(QWidget *box, const QString &label)
{
	auto score = [&label](const QString &text, const QWidget *w) {
		int s = 0;
		if (text.compare(label, Qt::CaseInsensitive) == 0)
			s = 4;
		else if (text.contains(label, Qt::CaseInsensitive))
			s = 1;
		else
			return 0;
		if (w && w->isVisible())
			s += 2;
		return s;
	};

	QWidget *best = nullptr;
	int bestScore = 0;

	for (QFormLayout *form : box->findChildren<QFormLayout *>()) {
		for (int r = 0; r < form->rowCount(); ++r) {
			const QLayoutItem *li = form->itemAt(r, QFormLayout::LabelRole);
			const QString text = ProbeRowLabelText(li ? li->widget() : nullptr);
			if (text.isEmpty())
				continue;
			QLayoutItem *fi = form->itemAt(r, QFormLayout::FieldRole);
			QWidget *w = fi ? fi->widget() : nullptr;
			if (!w)
				continue;
			const int s = score(text, w);
			if (s > bestScore) {
				bestScore = s;
				best = w;
			}
		}
	}

	/* A grouped row - OBSPropertiesView::AddRowGroup, the encoder form's Color Format / Color Space / Color
	 * Range trio - puts its label **beside** its box (above it when a narrow cell wrapped), in a cell layout, so
	 * no label-role entry names the pair. Walk those too: `field:` writes such a box through the widget's own
	 * setter exactly as it writes a normal row. Only a real field widget answers - the form's label-with-help-
	 * icon box is a QHBoxLayout whose second item is an icon label, and handing that to `field:` would set a
	 * value on a QLabel. (The grouped boxes also carry object names - <property>EncProp - so combo:, find: and
	 * geom: reach them directly.) */
	static const char *const fieldClasses[] = {"QComboBox", "QSpinBox",      "QDoubleSpinBox", "QCheckBox",
						   "QLineEdit", "QFontComboBox", "QPlainTextEdit", "QTextEdit"};

	for (QBoxLayout *cell : box->findChildren<QBoxLayout *>()) {
		for (int i = 0; i + 1 < cell->count(); ++i) {
			const QLayoutItem *li = cell->itemAt(i);
			const auto *lab = li ? qobject_cast<const QLabel *>(li->widget()) : nullptr;
			const QLayoutItem *fi = cell->itemAt(i + 1);
			QWidget *w = fi ? fi->widget() : nullptr;
			if (!lab || !w)
				continue;
			bool isField = false;
			for (const char *cls : fieldClasses) {
				if (w->inherits(cls)) {
					isField = true;
					break;
				}
			}
			if (!isField)
				continue;
			const int s = score(lab->text().remove(QChar('&')), w);
			if (s > bestScore) {
				bestScore = s;
				best = w;
			}
		}
	}
	return best;
}

/* The rows a property form offers, in the words the person reads beside each one. The same two walks
 * `field:` uses - a QFormLayout row, and a grouped row whose label sits beside its box - so what is listed
 * here is exactly what `field:` can reach, and what it cannot reach is what the user cannot set (AGENTS 9.2).
 *
 * Two lists rather than one because "the app does not offer this control" and "the control is hidden" are
 * different facts that look alike on screen: a retired control is removed while the form is built and has no
 * widget at all, while a widget of a region the dialog rebuilt is alive and hidden (AGENTS 8 rule 3). A case
 * that cannot tell the two apart scores a hidden row as a removed one. */
static QStringList ProbeFormRowLabels(QWidget *root, bool visibleOnly)
{
	QStringList labels;
	if (!root)
		return labels;

	const auto add = [&labels, visibleOnly](const QString &text, const QWidget *field) {
		if (text.trimmed().isEmpty())
			return;
		if (visibleOnly && !(field && field->isVisible()))
			return;
		if (!labels.contains(text))
			labels.append(text);
	};

	for (QFormLayout *form : root->findChildren<QFormLayout *>()) {
		for (int r = 0; r < form->rowCount(); ++r) {
			const QLayoutItem *li = form->itemAt(r, QFormLayout::LabelRole);
			const QString text = ProbeRowLabelText(li ? li->widget() : nullptr);
			if (text.isEmpty())
				continue;
			const QLayoutItem *fi = form->itemAt(r, QFormLayout::FieldRole);
			add(text, fi ? fi->widget() : nullptr);
		}
	}

	static const char *const fieldClasses[] = {"QComboBox", "QSpinBox",      "QDoubleSpinBox", "QCheckBox",
						   "QLineEdit", "QFontComboBox", "QPlainTextEdit", "QTextEdit"};

	for (QBoxLayout *cell : root->findChildren<QBoxLayout *>()) {
		for (int i = 0; i + 1 < cell->count(); ++i) {
			const QLayoutItem *li = cell->itemAt(i);
			const auto *lab = li ? qobject_cast<const QLabel *>(li->widget()) : nullptr;
			const QLayoutItem *fi = cell->itemAt(i + 1);
			QWidget *field = fi ? fi->widget() : nullptr;
			if (!lab || !field)
				continue;
			bool isField = false;
			for (const char *cls : fieldClasses) {
				if (field->inherits(cls)) {
					isField = true;
					break;
				}
			}
			if (!isField)
				continue;
			add(lab->text().remove(QChar('&')), field);
		}
	}

	return labels;
}

/* The row's value as its own widget states it - the read the write is scored against. */
static QString ProbeFieldValue(QWidget *w)
{
	if (const auto *sb = qobject_cast<const QSpinBox *>(w))
		return QString::number(sb->value());
	if (const auto *ds = qobject_cast<const QDoubleSpinBox *>(w))
		return QString::number(ds->value());
	if (const auto *cb = qobject_cast<const QCheckBox *>(w))
		return cb->isChecked() ? QStringLiteral("checked") : QStringLiteral("unchecked");
	if (const auto *co = qobject_cast<const QComboBox *>(w))
		return co->currentText();
	if (const auto *le = qobject_cast<const QLineEdit *>(w))
		return le->text();
	/* The fallback is the probe's own words for "this widget shows no text of its own" (ProbeText), which
	 * QWidget confirms: the base class has no text() to ask. */
	return ProbeText(w);
}

/* A choice's entry list, in the order the user reads it, with the current entry named. The entry's data
 * rides behind an '=' because a dropdown whose text is a human name is only scoreable from the widget when
 * the value the model stores is printed too: which codec id the entry "x265 Encoder" carries, which
 * OBS_SCALE_* the entry "Lanczos" carries - and which colour formats an encoder's "Color Format" dropdown
 * offers, since that list IS the product's promise about this adapter, filtered by libobs from the encoder's
 * own get_video_info (t84-rgb-offer scores it here and nowhere else). Empty for a widget that is not a
 * choice; the caller prints its own "(n/a)". */
static QString ProbeComboChoices(const QComboBox *cb)
{
	if (!cb)
		return QString();

	QString choices = QString::number(cb->currentIndex()) + " of " + QString::number(cb->count()) + ": ";
	for (int i = 0; i < cb->count(); ++i) {
		const QString data = cb->itemData(i).toString();
		choices += (i ? " | " : "") + QString::number(i) + ":" + cb->itemText(i) +
			   (data.isEmpty() ? QString() : "=" + data);
	}
	return choices;
}

/* The main-window family: the verbs rooted at the main window rather than at this dialog, defined as one
 * function below (UiProbeMainWindowVerb) so a step chain can run with no dialog built at all. True means
 * the verb belongs to that family and the caller has nothing left to do.
 *
 * It is dispatched by the CHAIN, once per step - RunUiProbe asks it first and only falls through to the
 * three dialog handlers when it declines. It must never be asked by two of those handlers as well: the
 * handlers are each called for every verb and ignore what they do not own, which is safe only while a verb
 * has exactly one home. A verb with two homes runs its effect twice, and dialog:'s second run is not a
 * harmless repeat - see the guard in its branch. */
static bool UiProbeMainWindowVerb(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
				  const QString &dir);

/* The verbs that touch one named control, and the two that change the frame around it. The named lookups go
 * through the whole dialog, because object names are unique by convention (setObjectName at the site that
 * creates the widget), which is what lets a step script drive a widget inside a card that was rebuilt
 * seconds ago. The four verbs this function used to own - dialog:, maindock:, mainmenu:, mainpick: - are
 * reached from RunUiProbe's single dispatch, so they still answer a settings case exactly as before. */
void OBSBasicSettings::UiProbeControl(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
				      QWidget *root)
{
	if (verb == "click") {
		if (QAbstractButton *b = ProbeFind<QAbstractButton>(this, arg, step)) {
			/* The click runs on the next event-loop turn. A button whose handler opens a MODAL dialog
			 * - "Add video encoder…", "Rename…" - runs a nested event loop INSIDE click(), and a
			 * synchronous click here parks this step and every step after it inside that dialog, with
			 * nothing left to answer it. Queued, the chain keeps its step gap and the dialog stays
			 * addressable by `dialog:`. The QPointer is the guard for the button being rebuilt away in
			 * the interval: a rebuild tears down the widgets this dialog owns. */
			const QString who = step;
			QPointer<QAbstractButton> guard(b);
			QTimer::singleShot(0, this, [guard, arg, who]() {
				if (guard) {
					guard->click();
				} else {
					ProbeMiss(who, "the queued click found '" + arg + "' gone");
				}
			});
			ProbeNote(verb, "queued a click on '" + arg + "' enabled=" + (b->isEnabled() ? "yes" : "no") +
						" visible=" + (b->isVisible() ? "yes" : "no") + " text='" + b->text() +
						"'");
		}
	} else if (verb == "combo") {
		if (QComboBox *c = ProbeFind<QComboBox>(this, arg, step)) {
			/* `combo:<name>` with no value is a **read**: the current entry's index, payload and text - the
			 * same three the write path prints when it sets one, so a gate can compare a state before and
			 * after some other field moved. A case needs the payload because a picker's visible text can
			 * name two different states: the rendition picker's head entry carries the summary of the whole
			 * ladder while only ITS data is empty (OBSBasicSettings::RestateRenditionPicker), so "the text
			 * still mentions 480p60" is also true of the overview - the data is what separates the rendition a
			 * person chose from the line that lists every rendition (AGENTS 8 rule 2). */
			if (arg2.isEmpty()) {
				ProbeNote(verb, "'" + arg + "' (read) index=" + QString::number(c->currentIndex()) +
							" data='" + c->currentData().toString() + "' text='" +
							c->currentText() + "' count=" + QString::number(c->count()));
				return;
			}
			/* `#<index>` addresses a **position**, which is what a case needs when an entry's data is
			 * an identifier the fixture cannot know: a provider's renditions are staged into the encoder pool
			 * under generated ids (the destination card's video-track picker), so a case that wants the
			 * 2160p60 rendition names its slot and reads the rendition back from the note below, which prints both
			 * the text and the data - the position is never the only witness (AGENTS 8 rule 2). */
			int at = -1;
			if (arg2.startsWith(QChar('#'))) {
				bool ok = false;
				const int want = arg2.mid(1).toInt(&ok);
				if (!ok || want < 0 || want >= c->count()) {
					ProbeMiss(step, "'" + arg2 + "' is not a valid index of '" + arg + "' (" +
								QString::number(c->count()) + " entries)");
					return;
				}
				at = want;
			} else {
				at = c->findText(arg2);
				if (at < 0)
					at = c->findData(arg2);
			}
			if (at < 0) {
				/* An **editable** combo (the def pane's resolution box, the advanced output's
				 * Rescale Output list) carries values its entry list cannot contain: a
				 * provider's 2048x1152 is no factor of a 4K canvas. Writing the line edit is
				 * what the keyboard does, the index moves to -1 with it, and the note says
				 * which of the two paths ran - a case that asserts a typed value has to know
				 * that it was typed and not selected. */
				if (c->isEditable()) {
					c->setCurrentText(arg2);
					ProbeNote(verb, "'" + arg + "' (typed) -> '" + c->currentText() +
								"' index=" + QString::number(c->currentIndex()));
					return;
				}
				ProbeMiss(step, "'" + arg2 + "' is not an entry of '" + arg + "' (" +
							QString::number(c->count()) + " entries)");
				return;
			}
			c->setCurrentIndex(at);
			ProbeNote(verb, "'" + arg + "' -> '" + c->currentText() + "' data='" +
						c->currentData().toString() + "'");
		}
	} else if (verb == "check") {
		if (QCheckBox *c = ProbeFind<QCheckBox>(this, arg, step)) {
			const bool want = arg2.isEmpty() ? true : (arg2.toInt() != 0);
			c->setChecked(want);
			ProbeNote(verb, "'" + arg + "' checked=" + (want ? "yes" : "no") + " text='" + c->text() + "'");
		}
	} else if (verb == "list") {
		/* A checkable QListWidget, addressed by the item's text. The def pane's destination picker
		 * (`encoderDefOverrideCards`) is a list of checkable items that no verb reached, and a control the
		 * probe cannot address is a control the gate cannot assert (AGENTS 8 rule 4).
		 *
		 * `list:<name>` alone dumps every item with its check state and its stored data - the read a
		 * case scores. `list:<name>:<text>` ticks, `list:<name>:<text>=0` unticks; the write goes through
		 * setCheckState so `itemChanged` fires the way a click fires it, which is the path the pane's
		 * staging marks the page on. The item's data is printed because the visible label is a card's
		 * name while the stored value is its id - the same reason `combo:` prints the entry's data. */
		QListWidget *lw = ProbeFind<QListWidget>(this, arg, step);
		if (!lw)
			return;
		const qsizetype flag = arg2.indexOf(QLatin1Char('='));
		const QString want_text = flag < 0 ? QString() : arg2.mid(flag + 1);
		const QString item_text = flag < 0 ? arg2 : arg2.left(flag);
		if (arg2.isEmpty()) {
			QStringList items;
			for (int i = 0; i < lw->count(); i++) {
				const QListWidgetItem *it = lw->item(i);
				if (!it)
					continue;
				const QString state = it->checkState() == Qt::Unchecked
							      ? QStringLiteral("off")
							      : (it->checkState() == Qt::PartiallyChecked
									 ? QStringLiteral("part")
									 : QStringLiteral("on"));
				items << it->text() + "=" + state + " data='" + it->data(Qt::UserRole).toString() + "'";
			}
			ProbeNote(verb, "'" + arg + "' " + QString::number(lw->count()) + " item(s): " +
						(items.isEmpty() ? QStringLiteral("(empty)") : items.join(" | ")));
			return;
		}
		/* Match like `combo:` does: a case-insensitive substring, with an exact match preferred. A list's
		 * items are the card names a fixture builds, and a gate should not have to know the locale's
		 * wording to tick one. */
		int exact = -1, loose = -1, matches = 0;
		for (int i = 0; i < lw->count(); i++) {
			const QListWidgetItem *it = lw->item(i);
			if (!it)
				continue;
			if (it->text().compare(item_text, Qt::CaseInsensitive) == 0) {
				if (exact < 0)
					exact = i;
				matches++;
			} else if (it->text().contains(item_text, Qt::CaseInsensitive)) {
				if (loose < 0)
					loose = i;
				matches++;
			}
		}
		const int at = exact >= 0 ? exact : loose;
		if (at < 0) {
			QStringList missing;
			for (int i = 0; i < lw->count(); i++) {
				if (const QListWidgetItem *it = lw->item(i))
					missing << it->text();
			}
			ProbeMiss(step,
				  "no item '" + item_text + "' in '" + arg + "' (items: " + missing.join(", ") + ")");
			return;
		}
		QListWidgetItem *it = lw->item(at);
		if (!it->flags().testFlag(Qt::ItemIsUserCheckable)) {
			ProbeMiss(step, "'" + it->text() + "' in '" + arg + "' is not a checkable item");
			return;
		}
		const bool want = want_text.isEmpty() ? true : (want_text.toInt() != 0);
		it->setCheckState(want ? Qt::Checked : Qt::Unchecked);
		ProbeNote(verb, "'" + arg + "' item '" + it->text() + "' checked=" + (want ? "yes" : "no") + " data='" +
					it->data(Qt::UserRole).toString() + "'" +
					(matches > 1 ? " (substring of " + QString::number(matches) + " items)" : ""));

	} else if (verb == "spin") {
		/* A named spin box, written through its own setter. `field:` reaches a row of a property form by
		 * its label and `text:` reaches a line edit, so the plain named QSpinBoxes had no write verb at
		 * all: a control the probe cannot address is a control the gate cannot assert (AGENTS 8 rule 4).
		 * The def pane's shape spin boxes were the reason the verb was added (round 66); round 67 replaced
		 * them with dropdowns and round 15 took the card's rescale family with them, which leaves the
		 * stream row's `streamKeyframeInterval` and the multitrack rows' number boxes as the class.
		 * The value goes in as the widget's own number, so valueChanged fires the way the keyboard fires
		 * it - the path an "does my edit survive" gate has to drive. The lookup is one QWidget find and
		 * then a cast: two typed lookups would log a MISS for the class that did not match, and a MISS is
		 * a case failure (t69 counts them). */
		QWidget *box = ProbeFind<QWidget>(this, arg, step);
		if (!box)
			return;
		if (QSpinBox *sb = qobject_cast<QSpinBox *>(box)) {
			const int before = sb->value();
			sb->setValue(arg2.toInt());
			ProbeNote(verb, "'" + arg + "' " + QString::number(before) + " -> " +
						QString::number(sb->value()) + " (QSpinBox, shown '" + sb->text() +
						"', range " + QString::number(sb->minimum()) + ".." +
						QString::number(sb->maximum()) + ")");
		} else if (QDoubleSpinBox *ds = qobject_cast<QDoubleSpinBox *>(box)) {
			const double before = ds->value();
			ds->setValue(arg2.toDouble());
			ProbeNote(verb, "'" + arg + "' " + QString::number(before) + " -> " +
						QString::number(ds->value()) + " (QDoubleSpinBox, shown '" +
						ds->text() + "')");
		} else {
			ProbeMiss(step, "'" + arg + "' is a " + QString::fromLatin1(box->metaObject()->className()) +
						", not a spin box (spin: writes a named QSpinBox/QDoubleSpinBox)");
		}
	} else if (verb == "text") {
		if (QLineEdit *e = ProbeFind<QLineEdit>(this, arg, step)) {
			e->setText(arg2);
			/* The commit is the user pressing Enter. setText() moves the widget and leaves the page's
			 * staged value where it was, and a field that stages on editingFinished - the endpoint
			 * fields, the per-destination ladder address - never hears about it. A key event goes
			 * through the widget's own handler and emits the signal from inside, which is the path a
			 * commit-driven field answers to. The note says what was done, because "the value is in
			 * the widget" is not "the page has the value". */
			QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
			QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
			/* Enter in a dialog does a second thing nobody asked for: a line edit forwards the key
			 * to the dialog's default button - here, OK - which applies the page, closes the dialog,
			 * and the chain of step timers dies with it (measured 2026-11-21: a list that typed a
			 * ladder address ended at that step, and the profile kept what was typed). So the
			 * buttons give up the default role for the commit and take it straight back: the field
			 * commits, and the person at the desk keeps their Enter.
			 *
			 * The buttons are asked themselves - `isDefault`/`autoDefault` are the Qt 4 API and are
			 * what a line edit consults; the QDialog accessor is newer than the Qt this tree builds
			 * against. `autoDefault` is cleared too, because a button in a dialog's layout takes the
			 * default role from the focus chain the moment a key arrives. */
			const auto buttons = findChildren<QPushButton *>();
			QList<QPushButton *> was_default, was_autodefault;
			for (QPushButton *b : buttons) {
				if (b->isDefault())
					was_default.append(b);
				if (b->autoDefault())
					was_autodefault.append(b);
				b->setDefault(false);
				b->setAutoDefault(false);
			}
			QApplication::sendEvent(e, &press);
			QApplication::sendEvent(e, &release);
			for (QPushButton *b : was_default)
				b->setDefault(true);
			for (QPushButton *b : was_autodefault)
				b->setAutoDefault(true);
			ProbeNote(verb, "'" + arg + "' = '" + e->text() +
						"' (Enter sent: a field that commits on editingFinished stages now" +
						(was_default.isEmpty() ? QString()
								       : QStringLiteral(", default button held)")) +
						')');
		}
	} else if (verb == "type") {
		/* Write a line edit and stop there. `text:` commits (it sends Return, because a field that
		 * stages on editingFinished never hears about setText), and since round 110 the provider ask is
		 * armed by that commit and not by the keystroke - so a gate that wants the burst the user
		 * reported ("we fetched like 10 times a stream config while I typed") has to be able to type
		 * WITHOUT committing. This verb is the fingers; `text:` is the Enter key.
		 *
		 * The written text is not printed for a field that says it carries a secret: the stream key
		 * line is Password echo and carries pregateSecret, and the probe's log is collected by the
		 * harness and copied beside the grabs (AGENTS 8 rule 8). The length is the measurement. */
		if (QLineEdit *e = ProbeFind<QLineEdit>(this, arg, step)) {
			e->setText(arg2);
			const bool secret = e->echoMode() == QLineEdit::Password ||
					    e->property("pregateSecret").toBool();
			ProbeNote(
				verb,
				"'" + arg + "' -> " +
					(secret ? QString::number(e->text().size()) +
							  QStringLiteral(" char(s), masked: the field carries a secret")
						: QStringLiteral("'") + e->text() + QStringLiteral("'")) +
					" (typed, not committed: no staging signal, no provider ask)");
		}
	} else if (verb == "focus" || verb == "unfocus") {
		/* The keyboard's two moves on a named widget: take it, give it back. A line edit commits when
		 * the keyboard leaves it and its text has changed - the click outside - and that commit is what
		 * arms a provider ask now, so a step script has to own the focus to measure the rule.
		 *
		 * setFocus() moves the keyboard inside the window; it does not activate the window, which is
		 * what keeps a probe run from taking the desk from the person at the box (AGENTS 9.10). The note
		 * names the widget that holds the keyboard afterwards, so a focus move that landed somewhere
		 * else is visible in the log and not in the pixels. */
		QWidget *w = ProbeFind<QWidget>(this, arg, step);
		if (!w)
			return;
		if (verb == "focus")
			w->setFocus(Qt::MouseFocusReason);
		else
			w->clearFocus(); /* no argument: QWidget::clearFocus() names the reason for setFocus only */
		QWidget *now = QApplication::focusWidget();
		const QString holder = now ? (now->objectName().isEmpty()
						      ? QString::fromLatin1(now->metaObject()->className())
						      : now->objectName())
					   : QStringLiteral("(none)");
		ProbeNote(verb, "'" + arg + "' " +
					(verb == "focus" ? QStringLiteral("took") : QStringLiteral("gave back")) +
					" the keyboard; focus now '" + holder + "'");
	} else if (verb == "field") {
		/* One row of a property form, by the label the user reads: `field:<view>:<label>` reads it,
		 * `field:<view>:<label>=<value>` writes it. The write goes through the widget's own setter, so the
		 * form's valueChanged -> WidgetInfo::ControlChanged -> OBSPropertiesView::Changed chain fires the
		 * way a hand on the keyboard fires it - which is the path an "does my edit survive" gate must
		 * drive. The def pane's defect of 2026-11-24 lived in exactly that chain: its Changed handler
		 * rebuilt the column, so the write landed in a form that was already being replaced, and the note
		 * here is what shows the difference (the value read back, not the value asked for). */
		const qsizetype eq = arg2.indexOf(QLatin1Char('='));
		const QString label = (eq < 0) ? arg2 : arg2.left(eq);
		const QString value = (eq < 0) ? QString() : arg2.mid(eq + 1);
		QWidget *box = ProbeFind<QWidget>(this, arg, step);
		if (!box)
			return;
		QWidget *field = ProbeFormRowField(box, label);
		if (!field) {
			ProbeMiss(step, "the property form of '" + arg + "' has no row labelled '" + label + "'");
			return;
		}
		const QString cls = QString::fromLatin1(field->metaObject()->className());
		const QString before = ProbeFieldValue(field);
		/* The widget's identity beside its class. A value read cannot tell "the row survived its
		 * restatement" from "the row was destroyed and rebuilt from the model": the rebuilt widget
		 * prints the same staged number from a NEW widget, and the old one stays findable as a hidden
		 * ghost (AGENTS 8 rule 3). A field that must keep the keyboard across its own signal
		 * (AGENTS 9.12) is therefore gated on this address - t95 compares it around a Bitrate write. */
		const QString where = QStringLiteral(" @0x") +
				      QString::number(static_cast<qulonglong>(reinterpret_cast<quintptr>(field)), 16);
		if (value.isEmpty()) {
			/* A read prints the row's value and, when the row is a choice, the entries it OFFERS - the
			 * same channel `label:` has long printed for a named widget, now reachable for a property-form
			 * row addressed by its label. The case this unlocked is the encoder's "Color Format"
			 * dropdown: that list is the product's capability promise about this adapter (libobs builds
			 * it by asking the encoder's own get_video_info), so "does this encoder offer RGB here" is a
			 * widget question, and a widget question is answered from the widget (AGENTS 9.2). */
			const QString entries = ProbeComboChoices(qobject_cast<const QComboBox *>(field));
			ProbeNote(verb, "'" + arg + "' row '" + label + "' = '" + before + "' (" + cls + ")" + where +
						(entries.isEmpty() ? QString() : " choices='" + entries + "'"));
			return;
		}
		bool settable = true;
		if (auto *sb = qobject_cast<QSpinBox *>(field)) {
			sb->setValue(value.toInt());
		} else if (auto *ds = qobject_cast<QDoubleSpinBox *>(field)) {
			ds->setValue(value.toDouble());
		} else if (auto *cb = qobject_cast<QCheckBox *>(field)) {
			cb->setChecked(value == QLatin1String("1") ||
				       value.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
		} else if (auto *co = qobject_cast<QComboBox *>(field)) {
			int at = co->findText(value, Qt::MatchFixedString);
			if (at < 0)
				at = co->findData(value);
			if (at < 0) {
				/* A string list's entry data is a **QByteArray** (propertyListToQVariant), so findData with a
				 * QString never matches - and the string form of that data is exactly what encoders.json
				 * stores and what the probe's choices= line prints. So compare the entry's own text form: the
				 * value a case writes is the value the file must carry. */
				for (qsizetype i = 0; i < co->count(); ++i) {
					if (co->itemData(i).toString() == value) {
						at = i;
						break;
					}
				}
			}
			if (at < 0) {
				ProbeMiss(step, "'" + value + "' is not an entry of the '" + label + "' row (" +
							QString::number(co->count()) + " entries)");
				return;
			}
			co->setCurrentIndex(at);
		} else if (auto *le = qobject_cast<QLineEdit *>(field)) {
			le->setText(value);
		} else {
			settable = false;
		}
		ProbeNote(verb, "'" + arg + "' row '" + label + "' " +
					(settable ? QStringLiteral("set ") : QStringLiteral("NOT SETTABLE ")) + before +
					" -> '" + ProbeFieldValue(field) + "' (" + cls + ")" + where);
	} else if (verb == "json") {
		/* The property form's stored values as the text its consumer reads them. The def pane's Apply, a
		 * card's track row and the profile page's encoder box all stage from exactly this buffer
		 * (`obs_data_get_json(view->GetSettings())`), and a widget's shown text cannot answer what the
		 * buffer holds: a combo whose index moved displays the new entry while the form's obs_data can
		 * still carry nothing, and the consumer that stages from it then writes "no settings" - which is
		 * the shape a "my edit snapped back" report arrives through (the NVENC preset report of
		 * 2026-11-25). `obs_data_get_json` returns the obs_data's OWN buffer: copy the text, release
		 * nothing (AGENTS 9.17). */
		QWidget *box = ProbeFind<QWidget>(this, arg, step);
		if (!box)
			return;
		const auto *view = qobject_cast<const OBSPropertiesView *>(box);
		if (!view) {
			ProbeMiss(step, "'" + arg + "' is not a property form (it is a " +
						QString::fromLatin1(box->metaObject()->className()) + ")");
			return;
		}
		const char *text = obs_data_get_json(view->GetSettings());
		ProbeNote(verb, "'" + arg + "' stored settings (" + QString::number(text ? int(strlen(text)) : -1) +
					" bytes) = '" + QString::fromUtf8(text ? text : "") + "'");

	} else if (verb == "size") {
		const QStringList wh = arg.split(QLatin1Char('x'), Qt::SkipEmptyParts);
		if (wh.size() != 2) {
			ProbeMiss(step, "'" + arg + "' is not WxH");
			return;
		}
		resize(wh[0].toInt(), wh[1].toInt());
		ProbeNote(verb, "dialog is " + QString::number(width()) + "x" + QString::number(height()));
	} else if (verb == "scroll" || verb == "scrollh") {
		const QString which = (verb == "scroll") ? QStringLiteral("vertically")
							 : QStringLiteral("horizontally");
		QScrollArea *area = OuterScrollArea(root);
		QScrollBar *bar = area ? (verb == "scroll" ? area->verticalScrollBar() : area->horizontalScrollBar())
				       : nullptr;
		if (!bar) {
			ProbeMiss(step, "the page does not scroll " + which);
			return;
		}
		bar->setValue(bar->value() + arg.toInt());
		ProbeNote(verb,
			  which + " to " + QString::number(bar->value()) + " of " + QString::number(bar->maximum()));
	} else if (verb == "changed") {
		/* Did the page ever tell the dialog it holds work to write? SaveSettings() dispatches on these
		 * nine flags, so "my edit did not stick" is always one of two facts: the model never changed
		 * (defpane's live{} answers that), or it changed and no flag was left raised for Apply to find.
		 * Apply itself is silent - it writes the files and clears the flags - so without this line a run
		 * cannot tell a save that was refused from a save that was never asked for (AGENTS 9.14: a
		 * refusal is spoken, never silent). */
		const QAbstractButton *applyBtn = ui->buttonBox ? ui->buttonBox->button(QDialogButtonBox::Apply)
								: nullptr;
		/* How many of THIS dialog are alive? The Output page's widgets address their staged model through
		 * the `this` that built them, so an edit that changes the pool without raising this instance's
		 * flag is the signature of a second dialog owning the cards - which no geometry dump shows and
		 * every file diff blames on the writer (AGENTS 8 rule 2: measure the channel the widget answers
		 * on). */
		qsizetype dialogCount = 0;
		for (QWidget *top : QApplication::topLevelWidgets()) {
			if (qobject_cast<const OBSBasicSettings *>(top))
				++dialogCount;
		}
		ProbeNote("changed", QString("general=%1 outputs=%2 audio=%3 video=%4 hotkeys=%5 a11y=%6 appearance=%7 "
					     "advanced=%8 destinations=%9 apply_enabled=%10 apply_toggles=%11 "
					     "apply_last=%12 apply_visible=%13 box_enabled=%14 touches=%15 dialogs=%16")
					     .arg(generalChanged ? "yes" : "no")
					     .arg(outputsChanged ? "yes" : "no")
					     .arg(audioChanged ? "yes" : "no")
					     .arg(videoChanged ? "yes" : "no")
					     .arg(hotkeysChanged ? "yes" : "no")
					     .arg(a11yChanged ? "yes" : "no")
					     .arg(appearanceChanged ? "yes" : "no")
					     .arg(advancedChanged ? "yes" : "no")
					     .arg(destinationsChanged ? "yes" : "no")
					     .arg(applyBtn && applyBtn->isEnabled() ? "yes" : "no")
					     .arg(applyToggles)
					     .arg(lastApplyEnabled ? "yes" : "no")
					     .arg(applyBtn && applyBtn->isVisible() ? "yes" : "no")
					     .arg(ui->buttonBox && ui->buttonBox->isEnabled() ? "yes" : "no")
					     .arg(destinationsTouchCalls)
					     .arg(dialogCount));
	} else if (verb == "close" || verb == "apply") {
		const QDialogButtonBox::StandardButton which = (verb == "apply") ? QDialogButtonBox::Apply
										 : QDialogButtonBox::Cancel;
		QAbstractButton *b = ui->buttonBox ? ui->buttonBox->button(which) : nullptr;
		if (!b) {
			ProbeMiss(step, "the dialog has no " + verb + " button");
			return;
		}
		/* QUEUED, like the `click:` verb: Apply can open a modal - a definition form whose values were never
		 * staged is staged by Apply now, and staging a provider ladder row asks first - and a synchronous
		 * press parks this step and every step after it inside that box with nothing left to answer it
		 * (measured 2026-11-26: the run sat 45 seconds on the 'apply' step and the quit timer ended it).
		 * The press lands on the next event-loop turn, which a following `delay:` covers, and a later
		 * `dialog:button=` step can reach the box. */
		QPointer<QAbstractButton> guard(b);
		QTimer::singleShot(0, this, [guard] {
			if (guard)
				guard->click();
		});
		ProbeNote(verb, "clicked " + verb +
					(verb == "apply" ? " (the staged edits are written now)"
							 : " (the staged edits dropped)") +
					", queued");
	}
}

/* sceneadd:<name>[+<folder path>][:<tag>]  /  folderadd:<name>[+<folder path>][:<tag>]
 *
 * Create one scene or one folder through the commands the Scenes dock's context menu runs -
 * OBSBasic::AddSceneWithDialog and SceneTree::AddFolder - and print where the row landed. Where it lands IS
 * the rule these gate: a thing created from inside a folder belongs at the front of that folder when the
 * folder's order is the person's own, and the earlier answer (appendRow everywhere, and no folder handed down
 * at all for the scene) is the report of 2026-12-11 - "it adds the folder at the complete bottom of the list".
 *
 * The read walks the **view's** model (the search filter a person actually sees through) down the
 * '/'-separated path, so row= and siblings= are the order painted and not a private model's. The top level is
 * printed on the same line because the other half of the rule is that a row created at the top still joins the
 * END of that list - the user's call of 2026-12-11 - and a gate that read only the folder could not see a
 * creation leak into the root, nor a root that stopped appending.
 *
 * sceneadd hands the flow a name instead of answering a modal: a step chain that opened the prompt would have
 * to block inside it, and the refusals, the undo entry and the placement are the person's own path (AGENTS 8
 * rule 1). A named folder must already exist - the product would *create* a missing path (FindOrCreateFolderPath
 * is what makes a move into a new folder work), and a harness must not lean on that, so a folder nobody made
 * yet answers MISS rather than measuring a row the fixture never described. */
static void ProbeSceneAddStep(const QString &verb, const QString &arg, const QString &arg2, const QString &step)
{
	QWidget *mainWidget = ProbeMainWindow(step);
	if (!mainWidget)
		return;
	OBSBasic *main = OBSBasic::Get();
	SceneTree *tree = ProbeFind<SceneTree>(mainWidget, "scenes", step);
	if (!tree || !main)
		return;

	/* folderread carries no child name, so its WHOLE argument is the folder. Reading the container out of the
	 * '+' half - the shape the two create verbs use - left it empty, and an empty container is the root: the
	 * line then printed the top level under a parent= nobody was asserting on, and a case scored the root
	 * while believing it scored the folder (measured the first run of t95: both folderread steps answered
	 * parent='(top level)' sort=none over the six root rows, and four assertions blamed the product for an
	 * order the reader had never looked at). The lookup below answers MISS for a path that is not there. */
	const bool reading = (verb == QLatin1String("folderread"));
	const QStringList parts = arg.split(QLatin1Char('+'), Qt::SkipEmptyParts);
	const QString childName = reading ? QString() : parts.value(0);
	const QString folderPath = reading ? arg : parts.value(1);
	const QString tag = !arg2.isEmpty() ? arg2 : (childName.isEmpty() ? folderPath : childName);

	if (childName.isEmpty() && !reading) {
		ProbeMiss(step, verb + ": nothing to create (the form is " + verb + ":<name>[+<folder>][:<tag>])");
		return;
	}
	if (reading && folderPath.isEmpty()) {
		/* The failure this closes is the one that cost a whole suite run: a read whose path did not reach the
		 * reader answered the TOP LEVEL - a real, populated list - and every assertion on it read as the
		 * folder's order. A read with no path must say so instead of measuring the root. */
		ProbeMiss(step, "folderread: name the folder to read (the form is folderread:<folder path>[:<tag>])");
		return;
	}

	QTreeView *view = tree->GetTreeView();
	QAbstractItemModel *vm = view ? view->model() : nullptr;
	if (!vm) {
		ProbeMiss(step, verb + ": the scene tree has no view model to read");
		return;
	}

	/* The container, addressed the way the tree addresses its own folders: names joined by '/'. */
	QModelIndex folderIdx;
	if (!folderPath.isEmpty()) {
		for (const QString &part : folderPath.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
			QModelIndex next;
			const qsizetype n = vm->rowCount(folderIdx);
			for (qsizetype i = 0; i < n; ++i) {
				const QModelIndex c = vm->index(static_cast<int>(i), 0, folderIdx);
				if (c.data(Qt::DisplayRole).toString() == part) {
					next = c;
					break;
				}
			}
			if (!next.isValid()) {
				ProbeMiss(step, verb + ": no folder '" + folderPath + "' in this collection");
				return;
			}
			folderIdx = next;
		}
	}
	auto rowCountIn = [vm, folderIdx]() {
		return static_cast<int>(vm->rowCount(folderIdx));
	};
	auto rowOf = [vm, folderIdx](const QString &name) {
		const qsizetype n = vm->rowCount(folderIdx);
		for (qsizetype i = 0; i < n; ++i) {
			if (vm->index(static_cast<int>(i), 0, folderIdx).data(Qt::DisplayRole).toString() == name)
				return static_cast<int>(i);
		}
		return -1;
	};
	auto namesIn = [vm, folderIdx](int cap) {
		QStringList all;
		const qsizetype n = vm->rowCount(folderIdx);
		for (qsizetype i = 0; i < n; ++i)
			all << vm->index(static_cast<int>(i), 0, folderIdx).data(Qt::DisplayRole).toString();
		QString shown = all.mid(0, cap).join(QLatin1Char('|'));
		if (n > cap)
			shown += QStringLiteral("...");
		return shown.isEmpty() ? QStringLiteral("(empty)") : shown;
	};

	const int rowsBefore = rowCountIn();
	const int topBefore = static_cast<int>(vm->rowCount());

	if (!reading) {
		if (verb == QLatin1String("sceneadd"))
			main->AddSceneWithDialog(folderPath, childName);
		else
			tree->AddFolder(childName, folderPath);
	}
	/* folderread makes nothing. It is the read that follows a switch: MarkSceneActive defers its folder's
	 * re-sort onto the next turn of the loop, so the order a moment after a click is the SORTED one - and that
	 * is where a creation's stamp earns its place. Read without it, a new row sitting in front of rows that
	 * have been used is indistinguishable from a new row that the sort is about to drop to the bottom. */

	/* A read has no new row to name, so row= answers the one positional question a read CAN ask: where the
	 * folder itself sits among its own siblings. -2 is left for the top level, which has no row of its own. */
	const int row = reading ? (folderIdx.isValid() ? folderIdx.row() : -2) : rowOf(childName);
	const int rowsAfter = rowCountIn();
	const int topAfter = static_cast<int>(vm->rowCount());

	obs_scene_t *cur = tree->GetCurrentScene();
	const QString currentName = cur ? QString::fromUtf8(obs_source_get_name(obs_scene_get_source(cur)))
					: QStringLiteral("(none)");

	QString sortText = QStringLiteral("none");
	if (!folderPath.isEmpty()) {
		switch (tree->GetFolderSortModeByPath(folderPath)) {
		case SceneSortMode::SortAZ:
			sortText = QStringLiteral("az");
			break;
		case SceneSortMode::SortZA:
			sortText = QStringLiteral("za");
			break;
		case SceneSortMode::SortByLastUsed:
			sortText = QStringLiteral("lastused");
			break;
		case SceneSortMode::SortNone:
			break;
		}
	}

	/* present= is the creation's own verdict - a refused duplicate name creates nothing, and a case reading
	 * only row=-1 could not tell that from a row it failed to find. expanded= is the promise that the person
	 * can SEE what was just made: a new row inside a collapsed folder is the press that produced nothing
	 * anyone can find (AGENTS 9.14). "n/a" is the top level, which has no row to open. */
	ProbeNote(verb, "tag='" + tag + "'" +
				(reading ? QString()
					 : QStringLiteral(" created='") + childName + QStringLiteral("' present=") +
						   (row >= 0 ? QStringLiteral("yes") : QStringLiteral("no"))) +
				" parent='" + (folderPath.isEmpty() ? QStringLiteral("(top level)") : folderPath) +
				"' row=" + QString::number(row) + " rows=" + QString::number(rowsBefore) + "->" +
				QString::number(rowsAfter) + " top_rows=" + QString::number(topBefore) + "->" +
				QString::number(topAfter) + " sort=" + sortText + " expanded=" +
				(folderIdx.isValid() && view->isExpanded(folderIdx) ? QStringLiteral("yes")
										    : QStringLiteral("n/a")) +
				" siblings='" + namesIn(8) + "' current='" + currentName + "'");
}

/* Counts the two events a QComboBox popup reacts to by closing itself. Qt's QComboBoxPrivateContainer filters Move
 * and Resize on the combo's window and hides the popup when either arrives, and that is the mechanism behind the
 * report of 2026-12-13: the headroom row's own restatement moved the control, and the list vanished under the
 * person's keys with the keyboard behind it.
 *
 * The step that measures that gesture cannot simply ask the popup whether it survived, because a suite run
 * deliberately never raises the window it measures (AGENTS 9.10) and a Qt::Popup over a window the WM never showed
 * witnesses nothing - so the promise is read off the channel that does not depend on the desktop: did the gesture
 * send a Move or a Resize to the control at all? Zero of them is exactly the condition the popup needed to stay up,
 * and it is measurable on a desktop that never drew it.
 *
 * It observes only. eventFilter returns false for every event, so nothing about the gesture is altered by being
 * measured - a probe that changed what it measures is the second-worst kind of witness (8 rule 2). */
class ProbeMoveResizeWatcher : public QObject {
public:
	using QObject::QObject;

	void installOn(QWidget *w)
	{
		if (w)
			w->installEventFilter(this);
	}

	int widgetMoves(const QWidget *w) const { return countFor(w, true); }
	int widgetResizes(const QWidget *w) const { return countFor(w, false); }
	int movesForWindow() const { return windowMoves; }
	int resizesForWindow() const { return windowResizes; }

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		QWidget *w = qobject_cast<QWidget *>(watched);
		if (!w)
			return false;
		const bool isWindow = w->isWindow();
		switch (event->type()) {
		case QEvent::Move:
			++moves[w];
			if (isWindow)
				++windowMoves;
			break;
		case QEvent::Resize:
			++resizes[w];
			if (isWindow)
				++windowResizes;
			break;
		default:
			break;
		}
		return false;
	}

private:
	int countFor(const QWidget *w, bool wantMoves) const
	{
		const QHash<const QWidget *, int> &map = wantMoves ? moves : resizes;
		const auto at = map.find(w);
		return at == map.end() ? 0 : at.value();
	}

	QHash<const QWidget *, int> moves;
	QHash<const QWidget *, int> resizes;
	int windowMoves = 0;
	int windowResizes = 0;
};

/* The verbs that measure and the verbs that write pixels. geom/pagegeom are the ones that explain a layout
 * defect (WIDE = clipped at the dialog edge, BELOW = under the fold, HIDDEN = not visible, so its geometry in
 * an older dump was stale); the grabs are the ones that show it. grab renders the content widget at its full
 * size, shot the scroll area as displayed - the pair is what tells a below-the-fold widget apart from a
 * clipped one, and both are the widget's own pixels, not a screenshot of the screen. */

void OBSBasicSettings::UiProbeReport(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
				     const QString &dir, QWidget *root, QWidget *page)
{
	/* The family rooted at the main window is asked by the chain, once, before this function is reached -
	 * deliberately not from here as well: a verb with two homes runs its effect twice per step. */
	if (verb == "idstate") {
		/* Why the Add dialog will or will not hand out one id. The answer is a relation between the
		 * model, the profile file, the profile directory, the definition pool and the running session, and
		 * any one of those can hold a name on its own - so a case (and a person at the window) needs it per
		 * candidate, not only as the suggestion the dialog happened to pick. `holders=` is the very list
		 * the refusal quotes: reserved with no holder named is a bug in this verb, never a rule (AGENTS
		 * 9.21: prove the identity from the object the state lives in). */
		const std::string id = arg.toStdString();
		const std::vector<std::string> holders = destinationEdits.idHolders(id);
		QStringList joined;
		for (const std::string &holder : holders)
			joined << QString::fromStdString(holder);
		/* A free id prints `holders=0 []`, never `['']`: the quoted form is what a case greps for a holder's
		 * name, and an empty pair of quotes reads as one holder whose name got lost (AGENTS 8 rule 9 - a
		 * witness that cannot be told apart from a broken reader is no witness). */
		const QString held = joined.isEmpty() ? QStringLiteral("[]")
						      : QStringLiteral("['") + joined.join(QStringLiteral("; ")) +
								QStringLiteral("']");

		/* The ghost columns. A removed destination's id is reusable now, and four kinds of state survive
		 * a delete while keyed by the id STRING rather than held by the card: the model's side maps (its
		 * staged reference list, the ladder preview its provider answered with, the [Stream-<id>] keys
		 * this page staged), the definitions the app fabricated for it, and this dialog's own staged
		 * rows. The next card under that name reads every one of them as its own - which is how a
		 * destination showing `No endpoint yet` printed `17160 kbps • 3 tracks` and three renditions
		 * badged `shared by twitch | twitch 2` on 2026-12-19.
		 *
		 * All zeroes after a Remove+Apply is the state this verb exists to PROVE, so every column
		 * prints even when empty: an absent column and a zero column read the same to a case grepping for
		 * a name (AGENTS 8 rule 2). `pool_ghost_defs` is the pool's census rather than this card's
		 * property - defs nobody names are a profile-level fact - and `ladder_rows` is the one column
		 * the model cannot answer, because that map belongs to the dialog. */
		const auto side = destinationEdits.cardSideState(id);
		QStringList staged_keys;
		for (const std::string &key : side.staged_keys)
			staged_keys << QString::fromStdString(key);
		QStringList ghost_defs;
		for (const std::string &defId : destinationEdits.unownedFabricatedDefs()) {
			const EncoderDef *def = destinationEdits.encoderPool().find(defId);
			ghost_defs
				<< (def ? QString::fromStdString(def->label)
					: QStringLiteral("(def %1)").arg(QString::fromStdString(defId.substr(0, 8))));
		}
		size_t ladder_rows = 0;
		const auto staged_rows = destinationLadderRenditions.find(id);
		if (staged_rows != destinationLadderRenditions.end())
			ladder_rows = staged_rows->second.size();

		ProbeNote(verb,
			  "'" + arg + "' taken=" + (destinationEdits.idTaken(id) ? "yes" : "no") +
				  " retired=" + (destinationEdits.idRetired(id) ? "yes" : "no") +
				  " reserved=" + (destinationEdits.idReserved(id) ? "yes" : "no") + " suggested='" +
				  QString::fromStdString(destinationEdits.makeId(id)) +
				  "' holders=" + QString::number(holders.size()) + " " + held +
				  " refs=" + (side.refs_present ? "present" : "none") +
				  " refs_video=" + QString::number(static_cast<qulonglong>(side.refs_video)) +
				  " refs_audio=" + QString::number(static_cast<qulonglong>(side.refs_audio)) +
				  " refs_renditions=" + QString::number(static_cast<qulonglong>(side.refs_renditions)) +
				  " preview=" + (side.preview ? "yes" : "no") + " preview_renditions=" +
				  QString::number(static_cast<qulonglong>(side.preview_renditions)) +
				  " staged_keys=" + QString::number(static_cast<qulonglong>(side.staged_keys.size())) +
				  (side.staged_keys.empty()
					   ? QString()
					   : QStringLiteral(" ['") + staged_keys.join(QStringLiteral("', '")) +
						     QStringLiteral("']")) +
				  " ladder_rows=" + QString::number(static_cast<qulonglong>(ladder_rows)) +
				  " pool_ghost_defs=" + QString::number(static_cast<qulonglong>(ghost_defs.size())) +
				  (ghost_defs.isEmpty()
					   ? QString()
					   : QStringLiteral(" ['") + ghost_defs.join(QStringLiteral("', '")) +
						     QStringLiteral("']")));
		return;
	}

	if (verb == "mtv") {
		/* The ladder address of one destination, and every source it can come from, on one line - in
		 * both views that exist: the profile's saved model and the settings dialog's staged one.
		 * The address is the switch of this feature (AGENTS 9.1): the destination's own service
		 * setting, else the address the service ships, else none - and the card renders those three
		 * as a value, a greyed placeholder and a refusal. A case that scores the switch has to read
		 * what the code sees, not the label it produced: this line separates a destination with no
		 * service object at all (createService answers null), a service that ships no address, a
		 * staged value that wins, and the address that was actually resolved.
		 *
		 * The staged column is not a duplicate. The page stages into its own StreamingDestinations
		 * and Apply writes it out, so an endpoint the user just picked is in the staged view and not
		 * in the saved one - and a card that reads the saved view tells the user "no provider address
		 * to ask" about a provider they just selected. A review of a card reads this pair. */
		const StreamingDestinations &dests = OBSBasic::Get()->Destinations();
		const std::string id = arg.toStdString();
		/* `own=` is what the destination carries by itself - which is not what serviceSetting()
		 * answers: that read resolves the endpoint, which is not the card's value twice over - the
		 * profile's service for a card that follows it, and the fields a built-in provider ships for
		 * the card that owns it (rtmp-common.c copies services.json out). Keyed on
		 * ownServiceSetting(). "The card wrote one" vs "the provider ships one" is what the box shows. */
		const bool owns = dests.ownsService(id);
		const std::string own = dests.ownServiceSetting(id, "multitrack_video_configuration_url");

		const std::string address = dests.multitrackLadderAddress(id);
		/* The profile's ladder document in the state the session acts on. The retired Stream tab's box
		 * wrote its text wrapped ({"text":"…"}), and the unwrapped document is the encoder set for a
		 * destination with no provider address to ask; one that carries no encoder_configurations is not
		 * a ladder and arms nothing. Printed as a state plus the stored size, because the size is how a
		 * case tells "the wrapper was read and unwrapped" from "the key is empty", and the state is what
		 * the session's precedence rule keys on. */
		const auto doc_state = dests.multitrackLadderDocumentState(id);
		const QString doc = doc_state == StreamingDestinations::LadderDocumentState::Usable
					    ? QStringLiteral("usable")
					    : (doc_state == StreamingDestinations::LadderDocumentState::NotALadder
						       ? QStringLiteral("not-a-ladder")
						       : QStringLiteral("none"));
		const std::string doc_raw = dests.configString(id, "MultitrackVideoConfigOverride", "");
		OBSServiceAutoRelease service = dests.createService(id);
		QString type = QStringLiteral("(no service object)"), shipped = QStringLiteral("(none)");
		if (service) {
			type = QString::fromUtf8(obs_service_get_id(service));
			OBSDataAutoRelease settings = obs_service_get_settings(service);
			const QString value =
				QString::fromUtf8(obs_data_get_string(settings, "multitrack_video_configuration_url"));
			shipped = value.isEmpty() ? QStringLiteral("(empty)") : value;
		}

		const std::string staged = destinationEdits.multitrackLadderAddress(id);
		OBSServiceAutoRelease staged_service = destinationEdits.createService(id);
		const QString staged_type = staged_service ? QString::fromUtf8(obs_service_get_id(staged_service))
							   : QStringLiteral("(no service object)");

		ProbeNote(
			verb,
			"'" + arg + "' address='" +
				(address.empty() ? QStringLiteral("(none)") : QString::fromStdString(address)) +
				"' own='" +
				(own.empty() ? (owns ? QStringLiteral("(empty)")
						     : QStringLiteral("(not owned: follows the profile's service)"))
					     : QString::fromStdString(own)) +
				"' service='" + type + "' service_setting='" + shipped + "'" + " staged='" +
				(staged.empty() ? QStringLiteral("(none)") : QString::fromStdString(staged)) +
				"' staged_service='" + staged_type + "'" + " doc='" + doc + "' doc_bytes='" +
				QString::number(doc_raw.size()) + "'" + [&]() {
					/* Two states kept apart, because the user's model keeps them apart: the
					 * GoLive API is the provider's settings request and the temporary key it
					 * hands back, while how many audio and video tracks this connection
					 * carries is the endpoint's own support - a plain RTMP/SRT/RIST endpoint
					 * can carry several, and a card with three audio mixes and the API off is
					 * a valid shape in this fork. So the tick, the provider address, both
					 * counts and the card's info line go on this one line, and t42 asserts
					 * them there. */
					const bool dev_mode = MultitrackVideoDeveloperModeEnabled();
					const int video_tracks =
						static_cast<int>(destinationEdits.videoTrackCount(id, dev_mode));
					const int audio_tracks = destinationEdits.streamingAudioTrackCount(id);
					const QString golive_name = "destGoLiveEnable_" + QString::fromStdString(id);
					const QString track_name = "destTrackInfo_" + QString::fromStdString(id);
					auto golive_check = ProbeFind<QWidget>(this, golive_name, step);
					auto track_info = ProbeFind<QLabel>(this, track_name, step);
					const QString fetched_url = destinationEdits.configString(
						id, "multitrack_video_configuration_url", "");
					QString extra = QStringLiteral(" golive='");
					extra += destinationEdits.multitrackEnabled(id) ? QStringLiteral("yes")
											: QStringLiteral("no");
					extra += QStringLiteral("' fetched='");
					extra += fetched_url.isEmpty() ? QStringLiteral("no") : QStringLiteral("yes");
					extra += QStringLiteral("' golive_row='");
					extra += golive_check ? (golive_check->isVisible() ? QStringLiteral("shown")
											   : QStringLiteral("hidden"))
							      : QStringLiteral("absent");
					extra += QStringLiteral("' video_tracks='") + QString::number(video_tracks);
					/* The ladder's own share beside the count that includes it, with the
					 * homes it can come from printed next to it: the document this card's request
					 * brought back (ladder_preview - the first home, and the answer to the claim
					 * the card carries now), the renditions this card's fetch staged in the pool
					 * (ladder_video, which is what survives a reopen once Apply wrote the defs),
					 * the profile's stored document (ladder_doc - the array a prepare feeds as
					 * custom_config), and the developer-mode ladder file (ladder_file). A
					 * card's slot list and a ladder fill one wire and the session obeys the
					 * ladder where both exist, so a gate has to see which of the four moved
					 * (AGENTS 9.1: a surface that prints both views is what makes the pair
					 * checkable). ladder_video answers 0 for a card that is not armed to
					 * stream a ladder, whatever the pool still holds from an earlier Apply,
					 * and it equals ladder_preview whenever a preview is in hand - the home that
					 * answered is the first non-zero of ladder_preview, then the pool's defs
					 * (their arithmetic is renditions= new=/shared=), then ladder_doc, then
					 * ladder_file. */
					extra += QStringLiteral("' ladder_video='") +
						 QString::number(destinationEdits.ladderVideoTrackCount(id, dev_mode)) +
						 QStringLiteral("' ladder_preview='") +
						 QString::number(destinationEdits.ladderPreviewRenditionCount(id));
					extra += QStringLiteral("' ladder_doc='") +
						 QString::number(destinationEdits.ladderDocumentRenditionCount(id));
					extra += QStringLiteral("' ladder_file='") +
						 QString::number(dev_mode
									 ? destinationEdits.ladderFileRenditionCount(id)
									 : size_t(0));
					/* The ladder import row and the rule that owns it. A card can hold a ladder
					 * nobody fetched - the provider-shaped JSON a person handed this destination -
					 * and the two questions a gate may ask about that control are the two the
					 * widget answers: whether it is offered here at all (`custom=` and
					 * `import_row=`, which is StreamingDestinations::isCustomEndpoint restated on
					 * every endpoint edit, AGENTS 9.2 - a row that is present but hidden is the
					 * provider-card state, and a row that is absent was never built), and what the
					 * card believes it holds (`import_file=` the path field, `import_state=` the
					 * verdict line the person reads). doc= above is the model's answer; these are
					 * the window's, and AGENTS 9.2 asks a UI assertion to read the window. Neither
					 * carries a secret: an imported ladder is a document, not a key (AGENTS 9.3). */
					/* The staged half of the same question. doc= above is what the PROFILE holds - the
					 * saved model, the state a session would run on. A card being edited holds a document
					 * that Apply has not written yet, and a surface that prints only one view of a
					 * two-view question is the drift AGENTS 9.1 names: the ladder address prints both
					 * (address= and staged=) for exactly this reason, and the document must too, or a
					 * mid-dialog import is unmeasurable from the probe and the gate has to assert on the
					 * wrong column. */
					const auto staged_doc = destinationEdits.multitrackLadderDocumentState(id);
					extra += QStringLiteral("' doc_staged='") +
						 (staged_doc == StreamingDestinations::LadderDocumentState::Usable
							  ? QStringLiteral("usable")
							  : (staged_doc == StreamingDestinations::LadderDocumentState::
										     NotALadder
								     ? QStringLiteral("not-a-ladder")
								     : QStringLiteral("none")));
					const QString iqid = QString::fromStdString(id);
					auto importRow = ProbeFind<QWidget>(this, "destLadderImportRow_" + iqid, step);
					auto importPath =
						ProbeFind<QLineEdit>(this, "destLadderImportPath_" + iqid, step);
					auto importState =
						ProbeFind<QLabel>(this, "destLadderImportState_" + iqid, step);
					extra += QStringLiteral("' custom='") + (destinationEdits.isCustomEndpoint(id)
											 ? QStringLiteral("yes")
											 : QStringLiteral("no"));
					extra += QStringLiteral("' import_row='");
					extra += importRow ? (importRow->isVisible() ? QStringLiteral("shown")
										     : QStringLiteral("hidden"))
							   : QStringLiteral("absent");
					extra += QStringLiteral("' import_file='") +
						 ((importPath && !importPath->text().isEmpty())
							  ? importPath->text()
							  : QStringLiteral("(none)")) +
						 QStringLiteral("'");
					extra += QStringLiteral("' import_state='") +
						 ((importState && !importState->text().isEmpty())
							  ? importState->text()
							  : QStringLiteral("(none)")) +
						 QStringLiteral("'");
					extra += QStringLiteral("' audio_tracks='") + QString::number(audio_tracks);
					/* The endpoint's own capacity, beside the counts: a card with 2 mixes on a WHIP
				 * endpoint is a legal state of this page, and the line the card shows is decided by
				 * this answer (AGENTS 3e). */
					extra += QStringLiteral("' multi_audio='") +
						 (destinationEdits.allowsMultiTrackAudio(id) ? QStringLiteral("yes")
											     : QStringLiteral("no"));
					/* Round 100: the audio row's whole state on this one line, model and widget
					 * side by side. The shape (the radio row for a provider the list names, the
					 * checklist for a hand-typed endpoint) is the endpoint's answer; the mix, the
					 * mask and the VOD copy are the numbers the connection is wired from; own= says
					 * which of them the card wrote and which it inherited from the profile's
					 * [AdvOut]; and *_row= is the widget's visibility, which is what a case scores
					 * the shape on (AGENTS 9.2). audio_tracks= above is the count the card's cost
					 * line uses - the same resolved read, so a cost and a track count cannot
					 * disagree (AGENTS 9.14). */
					const auto asel = destinationEdits.audioTrackSelection(id);
					auto audio_mix_list = [](unsigned mask) {
						QStringList names;
						for (int i = 0; i < 6; i++) {
							if ((mask & (1u << i)) != 0)
								names << QString::number(i + 1);
						}
						return names.isEmpty() ? QStringLiteral("(none)")
								       : names.join(QStringLiteral("+"));
					};
					auto audio_row_state = [this, step, &id](const QString &base) {
						const QString name = base + "_" + QString::fromStdString(id);
						auto w = ProbeFind<QWidget>(this, name, step);
						return w ? (w->isVisible() ? QStringLiteral("shown")
									   : QStringLiteral("hidden"))
							 : QStringLiteral("absent");
					};
					/* The leading ' closes multi_audio='yes' above: that quote lives in the string that
					 * opens the next field, and a field block inserted between them has to carry it. */
					extra += QStringLiteral("' audio_shape='") +
						 (asel.multi ? QStringLiteral("checks") : QStringLiteral("radios")) +
						 QStringLiteral("'");
					extra += QStringLiteral(" audio_mix='") + QString::number(asel.mixer_idx) +
						 QStringLiteral("'");
					extra += QStringLiteral(" audio_mask='") + audio_mix_list(asel.mask) +
						 QStringLiteral("'");
					extra += QStringLiteral(" audio_own='mix=%1,mask=%2,vod=%3'")
							 .arg(asel.own_mixer ? QStringLiteral("yes")
									     : QStringLiteral("no"))
							 .arg(asel.own_mask ? QStringLiteral("yes")
									    : QStringLiteral("no"))
							 .arg(asel.own_vod ? QStringLiteral("yes")
									   : QStringLiteral("no"));
					extra += QStringLiteral(" audio_vod='avail=%1,on=%2,idx=%3,copy=%4'")
							 .arg(asel.vod_available ? QStringLiteral("yes")
										 : QStringLiteral("no"))
							 .arg(asel.vod_enabled ? QStringLiteral("yes")
									       : QStringLiteral("no"))
							 .arg(asel.vod_idx)
							 .arg(destinationEdits.vodTrackMixerIdx(id));
					/* The words of a refusal, so a case can tell "the service takes none" from "the copy
					 * is of the mix already going up" - the states a card's unticked box shares. */
					extra += QStringLiteral(" audio_vod_refusal='") +
						 QString::fromStdString(asel.vod_refusal) + QStringLiteral("'");

					extra += QStringLiteral(" audio_row='") +
						 audio_row_state(QStringLiteral("destAudioRow")) + QStringLiteral("'");
					extra += QStringLiteral(" audio_radio_row='") +
						 audio_row_state(QStringLiteral("destAudioRadioRow")) +
						 QStringLiteral("'");
					extra += QStringLiteral(" audio_check_row='") +
						 audio_row_state(QStringLiteral("destAudioCheckRow")) +
						 QStringLiteral("'");
					extra += QStringLiteral(" audio_vod_row='") +
						 audio_row_state(QStringLiteral("destAudioVodRow")) +
						 QStringLiteral("'");
					extra += QStringLiteral("' track_info='");
					extra += track_info ? (track_info->isVisible() ? QStringLiteral("shown")
										       : QStringLiteral("hidden"))
							    : QStringLiteral("absent");
					extra += QStringLiteral("' track_info_text='") +
						 (track_info ? track_info->text() : QStringLiteral("(none)")) +
						 QStringLiteral("'");
					/* The card's answer beside the engine's, because the two are not the same
					 * question and the difference is the point: `golive=` above is the stored key
					 * with its historic "absent means on" (multitrackEnabled), the value the arming
					 * rule reads; `tick=` is what the checkbox shows (multitrackTickState - the key
					 * when the profile carries one, else "is there a ladder to ask for"), and
					 * `api_known=` names that fact. A case that scores the widget's default has to
					 * see all three, because the rule is that the display moves and the stream
					 * does not: for a card with no ladder, api_known='no' tick='no' golive='yes' is
					 * the shape of "the fetch is off, the session was never armed". */
					extra += QStringLiteral(" api_known='") +
						 (destinationEdits.multitrackLadderSourcePresent(id, dev_mode)
							  ? QStringLiteral("yes")
							  : QStringLiteral("no"));
					extra += QStringLiteral("' tick='") +
						 (destinationEdits.multitrackTickState(id, dev_mode)
							  ? QStringLiteral("yes")
							  : QStringLiteral("no"));
					extra += QStringLiteral("'");
					/* The page's uncommitted profile keys (StreamingDestinations::
					 * setStagingProfileKeys): the count that must be non-zero after a card edit and
					 * zero again in the profile file after a Cancel. `golive=`/`tick=` above answer
					 * what the card shows; this answers whether anything reached the profile, and it
					 * is the channel a Cancel test asserts because the file is the other half. */
					extra += QStringLiteral(" staged_keys='") +
						 QString::number(static_cast<long long>(
							 destinationEdits.stagedProfileKeyCount())) +
						 QStringLiteral("'");
					/* The auto-fetch's state. `auto_fetch=` is this card's request timer:
					 * 'inflight' while a ladder request is on the wire (the press and the
					 * card's own ask share the one flag), 'armed' while a re-armed timer is
					 * due, 'idle' when nothing is pending. `preview=` says the dialog holds a
					 * fetched document for this card, whoever asked for it - the fact a case
					 * needs beside the staged rows and the ladder line, because those two
					 * look the same whether the page asked or a press did. */
					const auto fetch_timer = destinationLadderFetchTimers.find(id);
					extra += QStringLiteral(" auto_fetch='");
					if (destinationLadderFetchInFlight.count(id))
						extra += QStringLiteral("inflight");
					else if (fetch_timer != destinationLadderFetchTimers.end() &&
						 fetch_timer->second && fetch_timer->second->isActive())
						extra += QStringLiteral("armed");
					else
						extra += QStringLiteral("idle");
					/* The page-open pump, on the same line: `auto_busy='a'` is the card
					 * whose automatic request is on the wire and `auto_queued='N'` the cards
					 * waiting behind it. The pair is the witness of the one-at-a-time rule -
					 * queued draining while busy names exactly one card - and a card the
					 * guards refuse shows in neither, which is how a case tells "no
					 * provider to ask" from "the page never asked". */
					extra += QStringLiteral(" auto_busy='") +
						 (destinationLadderAutoBusy.empty()
							  ? QStringLiteral("(none)")
							  : QString::fromStdString(destinationLadderAutoBusy));
					extra += QStringLiteral("' auto_queued='") +
						 QString::number(destinationLadderAutoQueue.size());
					extra += QStringLiteral("' preview='") +
						 (destinationLadderPreviews.count(id) ? QStringLiteral("yes")
										      : QStringLiteral("no")) +
						 QStringLiteral("'");

					/* The ask ledger (round 110). `asks='N'` is how many ladder requests this dialog sent
					 * for this card, press included - the number the user's report of 2026-11-30 was about
					 * ("we fetched like 10 times a stream config while I typed") and the number the commit
					 * rule is scored on: a burst of `type:` steps must not move it at all, and the
					 * `unfocus:` commit (the click outside) must move it by exactly one.
					 * `last_ask='Nms'` ages the newest request against the floor's own window,
					 * `last_ask='never'` names a card nobody asked. `ask_held=` says which belt refused the
					 * last automatic ask - 'same-question' (the last request asked exactly this and its
					 * answer is in hand), 'floor' (it lands inside kLadderAskFloorMs of the last one, so
					 * the card's own timer re-armed for the remainder) - and '(none)' when nothing is
					 * held. No address, key or claim string is printed here: the ledger keeps a hash of
					 * the claim (the key is hashed and stored nowhere), and the probe channel carries no
					 * secret (AGENTS 8 rule 8, 9.3). */
					const auto asks = destinationLadderAskCount.find(id);
					const auto at = destinationLadderAskAt.find(id);
					const auto held = destinationLadderAskHeld.find(id);
					extra += QStringLiteral(" asks='") +
						 QString::number(
							 asks == destinationLadderAskCount.end() ? 0 : asks->second);
					extra += QStringLiteral("' last_ask='");
					if (at == destinationLadderAskAt.end() || !ladderAskClock.isValid())
						extra += QStringLiteral("never");
					else
						extra += QString::number(ladderAskClock.elapsed() - at->second) +
							 QStringLiteral("ms");
					extra += QStringLiteral("' ask_held='") +
						 (held == destinationLadderAskHeld.end() ? QStringLiteral("(none)")
											 : held->second);
					extra += QStringLiteral("'");

					/* The answer cache (round 103), beside the ledger it belongs to. `cache=`
					 * is what the process-wide cache did for this card's last ask:
					 * 'hit' (the provider was not dialled - this app already holds its answer
					 * to this claim), 'miss' (the page asked and nothing was stored),
					 * 'expired' (an answer was stored and had passed the 48 h window),
					 * 'forced' (a press, which reads no cache), '(none)' (this card has not
					 * asked in this dialog). `cache_age=` is that answer's age in ms when one
					 * was stored, so "it came from the cache" is a number and not a feeling.
					 * `cache_entries=` counts what the **process** holds, which is the point
					 * of the feature: asks= counts this dialog's requests, and the pair is
					 * what shows a second dialog opening with no request at all - a
					 * dialog-scoped map could never show that. No document bytes, no address
					 * and no key are printed here (AGENTS 8 rule 8, 9.3). */
					const auto cstate = destinationLadderCacheStates.find(id);
					const auto cage = destinationLadderCacheAges.find(id);
					extra += QStringLiteral(" cache='") +
						 (cstate == destinationLadderCacheStates.end()
							  ? QStringLiteral("(none)")
							  : cstate->second);
					extra += QStringLiteral("' cache_age='");
					if (cage == destinationLadderCacheAges.end() || cage->second < 0)
						extra += QStringLiteral("(none)");
					else
						extra += QString::number(cage->second) + QStringLiteral("ms");
					extra += QStringLiteral("' cache_entries='") +
						 QString::number(GoLiveConfig::Cache::Instance().Count()) +
						 QStringLiteral("'");

					/* What this destination's request will carry for size and rate, as the
					 * engine reads it: the two Auto flags and the claim behind them, in the
					 * staged view the card writes (Apply is what moves the saved one). The
					 * provider sees the request body, not this line - and the line is the
					 * offline witness of the same numbers, so a case can score the row
					 * before anything dials (AGENTS 9.14). `(canvas)` / `(session)` name the
					 * Auto state: no claim written, the request reports what runs.
					 *
					 * The widget states ride beside them because the row is the promise:
					 * `maxres_auto=` is the one checkbox that moves both flags, and the two
					 * field texts are what the user sees as "what goes out". */
					const bool staged_size_auto =
						destinationEdits.configBool(id, "MultitrackVideoRequestSizeAuto", true);
					const bool staged_fps_auto =
						destinationEdits.configBool(id, "MultitrackVideoRequestFpsAuto", true);
					const long long claim_w =
						destinationEdits.configInt(id, "MultitrackVideoRequestCanvasWidth", 0);
					const long long claim_h =
						destinationEdits.configInt(id, "MultitrackVideoRequestCanvasHeight", 0);
					const long long claim_fn =
						destinationEdits.configInt(id, "MultitrackVideoRequestFps", 0);
					const long long claim_fd = destinationEdits.configInt(
						id, "MultitrackVideoRequestFpsDenominator", 1);
					extra += QStringLiteral(" size_auto='") +
						 (staged_size_auto ? QStringLiteral("yes") : QStringLiteral("no"));
					extra += QStringLiteral("' fps_auto='") +
						 (staged_fps_auto ? QStringLiteral("yes") : QStringLiteral("no"));
					extra += QStringLiteral("' claim_size='") +
						 (claim_w > 0 && claim_h > 0
							  ? QStringLiteral("%1x%2").arg(claim_w).arg(claim_h)
							  : QStringLiteral("(canvas)"));
					extra += QStringLiteral("' claim_fps='") +
						 (claim_fn > 0 && claim_fd > 0
							  ? QStringLiteral("%1/%2").arg(claim_fn).arg(claim_fd)
							  : QStringLiteral("(session)"));
					/* The claim's provenance - the pair that separates a number somebody
					 * chose from a canvas the field happened to be showing. The field and the
					 * two lists can all be honest while the card still asks the provider for
					 * a picture this session does not run: the claim keys ARE the request
					 * (constructMultitrackClaim reads them behind the Auto flags), and they
					 * can have been copied from a session the profile's [Video] section has
					 * since moved away from - the .ini edited, a profile copied in, no UI
					 * event anywhere. `claim_from=` is the session recorded when the claim was
					 * committed (the same text live_canvas below carries), and `claim_state=`
					 * is the card's judgement of that pair: `followed` repaired a copy just
					 * now, `chosen` is the user's number and only the sentence under the row
					 * speaks it, `current` means claim and session agree (t88). */
					const QString claim_from = QString::fromUtf8(
						destinationEdits.configString(id, "MultitrackVideoRequestClaimedFrom"));
					extra += QStringLiteral("' claim_from='") +
						 (claim_from.isEmpty() ? QStringLiteral("(unstamped)") : claim_from);
					const auto claim_state = destinationMaxResClaimStates.find(id);
					extra += QStringLiteral("' claim_state='") +
						 (claim_state != destinationMaxResClaimStates.end()
							  ? claim_state->second
							  : QStringLiteral("(not judged)"));
					const QString suffix = QString::fromStdString(id);
					auto maxres_row = ProbeFind<QWidget>(this, "destMtvMaxResRow_" + suffix, step);
					extra += QStringLiteral("' maxres_row='");
					extra += maxres_row ? (maxres_row->isVisible() ? QStringLiteral("shown")
										       : QStringLiteral("hidden"))
							    : QStringLiteral("absent");
					auto maxres_auto =
						ProbeFind<QCheckBox>(this, "destMtvMaxResAuto_" + suffix, step);
					extra += QStringLiteral("' maxres_auto='");
					extra += maxres_auto ? (maxres_auto->isChecked() ? QStringLiteral("on")
											 : QStringLiteral("off"))
							     : QStringLiteral("absent");
					auto maxres_field = ProbeFind<QComboBox>(this, "destMtvMaxRes_" + suffix, step);
					extra +=
						QStringLiteral("' maxres_field='") +
						(maxres_field ? maxres_field->currentText() : QStringLiteral("(none)"));
					auto maxres_fps_field =
						ProbeFind<QComboBox>(this, "destMtvMaxResFps_" + suffix, step);
					extra += QStringLiteral("' maxres_fps_field='") +
						 (maxres_fps_field ? maxres_fps_field->currentText()
								   : QStringLiteral("(none)"));
					auto maxres_info = ProbeFind<QLabel>(this, "destMtvMaxResInfo_" + suffix, step);
					/* The two lists themselves, not only the text they carry. A field that
					 * still shows an old number cannot tell a stale list from a claim the
					 * user typed, and the row's promise is about the ceiling it offers: the
					 * report of 2026-12-07 was a 4K session whose dropdown stopped at
					 * 1280x720. `live_canvas=` rides beside them so a case scores the PAIR -
					 * the list, and the session the list was built from - instead of
					 * trusting that the two agree. */
					obs_video_info live = {};
					const bool have_live = obs_get_video_info(&live);
					extra += QStringLiteral("' live_canvas='");
					extra += have_live ? QStringLiteral("%1x%2@%3/%4")
								     .arg(live.base_width)
								     .arg(live.base_height)
								     .arg(live.fps_num)
								     .arg(live.fps_den)
							   : QStringLiteral("(none)");
					auto combo_items = [](QComboBox *box) {
						QStringList items;
						if (box) {
							for (int i = 0; i < box->count(); i++)
								items << box->itemText(i);
						}
						return items.isEmpty() ? QStringLiteral("(empty)")
								       : items.join(QLatin1Char('|'));
					};
					extra += QStringLiteral("' maxres_items='") + combo_items(maxres_field);
					extra += QStringLiteral("' maxres_fps_items='") + combo_items(maxres_fps_field);
					extra += QStringLiteral("' maxres_info='") +
						 (maxres_info ? maxres_info->text() : QStringLiteral("(none)"));
					extra += QStringLiteral("'");
					/* The two body inspectors of round 105, as the widget state a case has
					 * to read rather than as a guess about it (AGENTS 8 rule 2). The
					 * buttons ride the GoLive API section's header line - the half of a
					 * shut section that stays visible - and
					 * follow the Go-Live tick: a card whose provider is off shows neither,
					 * and a disabled button is one whose tooltip names the reason - the
					 * request needs an address to build a claim from, the response needs
					 * an answer to have arrived. `*_win` says whether that body's window is
					 * open **now**, which is the witness that separates "the button opened
					 * its window" from "the button did nothing": a case clicks, reads this,
					 * and only then reads the text out of the named view. */
					auto inspector_state = [this, step](const QString &name) {
						auto btn = ProbeFind<QPushButton>(this, name, step);
						if (!btn)
							return QStringLiteral("absent:dis");
						return QStringLiteral("%1:%2").arg(
							btn->isVisible() ? QStringLiteral("shown")
									 : QStringLiteral("hidden"),
							btn->isEnabled() ? QStringLiteral("en")
									 : QStringLiteral("dis"));
					};
					extra += QStringLiteral(" post_btn='") +
						 inspector_state(QStringLiteral("destinationGoLivePost_") + suffix) +
						 QStringLiteral("'");
					extra +=
						QStringLiteral(" response_btn='") +
						inspector_state(QStringLiteral("destinationGoLiveResponse_") + suffix) +
						QStringLiteral("'");
					auto shown_window = [this](const QString &name) {
						auto view = findChild<QPlainTextEdit *>(name);
						return (view && view->isVisible()) ? QStringLiteral("open")
										   : QStringLiteral("none");
					};
					extra += QStringLiteral(" post_win='") +
						 shown_window(QStringLiteral("destinationGoLiveBodyView_") + suffix +
							      QStringLiteral("_post")) +
						 QStringLiteral("'");
					extra += QStringLiteral(" response_win='") +
						 shown_window(QStringLiteral("destinationGoLiveBodyView_") + suffix +
							      QStringLiteral("_response")) +
						 QStringLiteral("'");
					/* B2: what the last fetch staged, as numbers. The counts are what a case
					 * scores - rows, defs added, defs shared, near matches that differ - and the
					 * per-row list names the provider row with the front of the def id and its
					 * state: '+' created now, '=' an existing def named, '~' a match whose
					 * settings differ. That is how a re-fetch that doubled the pool, or a second
					 * destination that made a def the first one already had, shows up as the
					 * arithmetic it is rather than as a screenshot. Nothing secret rides here:
					 * rows, ids and counts (AGENTS 9.3). */
					const auto staged_rows = destinationLadderRenditions.find(id);
					extra += QStringLiteral("' renditions='");
					if (staged_rows == destinationLadderRenditions.end() ||
					    staged_rows->second.empty()) {
						extra += QStringLiteral("(none staged)");
					} else {
						int fresh = 0, shared = 0, diffs = 0;
						for (const LadderRendition &rendition : staged_rows->second) {
							if (rendition.created)
								fresh++;
							else if (rendition.shared)
								shared++;
							if (!rendition.diff.empty())
								diffs++;
						}
						extra += QStringLiteral("n=%1 new=%2 shared=%3 differ=%4 rows=")
								 .arg(int(staged_rows->second.size()))
								 .arg(fresh)
								 .arg(shared)
								 .arg(diffs);
						for (const LadderRendition &rendition : staged_rows->second) {
							const QString state = rendition.created
										      ? QStringLiteral("+")
										      : (rendition.diff.empty()
												 ? QStringLiteral("=")
												 : QStringLiteral("~"));
							extra += QStringLiteral(" %1/%2%3")
									 .arg(QString::fromStdString(rendition.row))
									 .arg(QString::fromStdString(
										 rendition.defId.substr(0, 8)))
									 .arg(state);
						}
					}
					extra += QStringLiteral("'");
					return extra;
				}());
	} else if (verb == "net") {
		/* The five RTMP socket options of one destination card, on one line, in the three views that have
		 * to agree: the profile's [Output] base that Settings > Advanced > Network edits, the card's
		 * staged answer, and the settings carried by the output a running connection holds.
		 *
		 * The pair of model columns is the feature. An override that never reached the engine reads as
		 * card values that stayed in the profile, and a card that read the saved model rather than the
		 * staged one would describe a stream the user has already left (AGENTS 9.1) - so `staged_*` and
		 * `base_*` are printed apart and `source=` names which of the two the connection will use.
		 *
		 * The widget columns are what a refusal looks like from outside: the row that is hidden, the
		 * field that is greyed, and the note line that says why. The card is the surface that speaks a
		 * value the plugin will not honour (AGENTS 9.14), so a gate has to read the speaking and not
		 * guess it from the model.
		 *
		 * `wire_*` is read back through obs_output_get_settings() - the very call rtmp-stream.c's
		 * init_connect() makes when the connection opens - so it is what the plugin saw, not what the UI
		 * asked for. It is taken only while the runtime reports a running connection, and the state is
		 * printed beside it: the raw output of a connection is retired when its session comes down, so a
		 * bare non-null test is not the question (AGENTS 9.15). */
		const std::string id = arg.toStdString();
		const QString suffix = QString::fromStdString(id);
		const auto staged = destinationEdits.networkPolicy(id);
		const auto base = destinationEdits.profileNetworkPolicy();

		/* One lookup by object name each, read as whatever it turns out to be. findChild rather than
		 * ProbeFind on purpose: ProbeFind prints a MISS for every name it cannot find, and this verb asks
		 * for fourteen widgets, several of which a card legitimately does not show (the two Windows-only
		 * rows on another platform, the two grey lines while there is nothing to say). The disappearance
		 * of the **set** is the failure that has to be loud, and that is the one MISS line below
		 * (AGENTS 8 rule 1). */
		const QString override_name = QStringLiteral("destNetOverride_") + suffix;
		if (findChild<QCheckBox *>(override_name) == nullptr) {
			ProbeMiss(step, "net: destination '" + arg + "' carries no network rows ('" + override_name +
						"' is not on the page)");
			return;
		}

		auto on_off = [](bool value) {
			return value ? QStringLiteral("on") : QStringLiteral("off");
		};
		auto find_widget = [this](const QString &name) -> QWidget * {
			return findChild<QWidget *>(name);
		};
		auto widget_state = [](QWidget *w) -> QString {
			if (!w)
				return QStringLiteral("absent");
			QString state = w->isVisible() ? QStringLiteral("shown") : QStringLiteral("hidden");
			state += w->isEnabled() ? QStringLiteral(":en") : QStringLiteral(":dis");
			if (auto check = qobject_cast<QCheckBox *>(w))
				state += check->isChecked() ? QStringLiteral(":on") : QStringLiteral(":off");
			else if (auto combo = qobject_cast<QComboBox *>(w))
				state += QStringLiteral(":'%1'").arg(combo->currentText());
			return state;
		};
		auto label_text = [this](const QString &name) -> QString {
			/* The text ALWAYS, and the visibility as a separate column. A label inside a collapsed card is
			 * hidden by its ancestors, and printing only '(hidden)' there would swallow the one thing this
			 * verb exists to measure - what the card says about a value that will not be honoured
			 * (AGENTS 8 rule 3: assert the state, never the absence; and 9.19: a hidden half is still a
			 * fact about the widget). */
			auto label = findChild<QLabel *>(name);
			if (!label)
				return QStringLiteral("(absent)");
			return label->text();
		};
		auto label_shown = [this](const QString &name) -> QString {
			auto label = findChild<QLabel *>(name);
			if (!label)
				return QStringLiteral("absent");
			return label->isVisible() ? QStringLiteral("shown") : QStringLiteral("hidden");
		};
		auto row_state = [this, &suffix](const char *tag) -> QString {
			auto row = findChild<QWidget *>(QStringLiteral("destNet") + QString::fromLatin1(tag) +
							QStringLiteral("Row_") + suffix);
			if (!row)
				return QStringLiteral("absent");
			return row->isVisible() ? QStringLiteral("shown") : QStringLiteral("hidden");
		};

		QString line =
			QStringLiteral("'") + arg + QStringLiteral("' protocol='") +
			QString::fromStdString(destinationEdits.serviceProtocol(id)) + QStringLiteral("' source='") +
			(staged.overridden ? QStringLiteral("card") : QStringLiteral("profile")) +
			QStringLiteral("' override='") + widget_state(find_widget(override_name)) +
			QStringLiteral("' family='") + widget_state(find_widget("destNetFamily_" + suffix)) +
			QStringLiteral("' bind='") + widget_state(find_widget("destNetBind_" + suffix)) +
			QStringLiteral("' dyn='") + widget_state(find_widget("destNetDyn_" + suffix)) +
			QStringLiteral("' optim='") + widget_state(find_widget("destNetOptim_" + suffix)) +
			QStringLiteral("' pacing='") + widget_state(find_widget("destNetPacing_" + suffix)) +
			QStringLiteral("' rows='") + row_state("Family") + "," + row_state("Bind") + "," +
			row_state("Dyn") + "," + row_state("Optim") + "," + row_state("Pacing") +
			QStringLiteral("' summary='") + label_text("destNetSummary_" + suffix) +
			QStringLiteral("' summary_shown='") + label_shown("destNetSummary_" + suffix) +
			QStringLiteral("' note='") + label_text("destNetNote_" + suffix) +
			QStringLiteral("' note_shown='") + label_shown("destNetNote_" + suffix) + QStringLiteral("'");
		/* The two model columns. `staged_` is what Apply would write and what the engine reads for a card
		 * that overrides; `base_` is the Advanced page's answer, which is what a card that does not
		 * override shows and streams. The five ride on one line so a case asserts the whole tuple at
		 * once - this is one decision, and an assertion per value would let a half-moved group pass. */
		line += QStringLiteral(" staged_bind='%1' staged_family='%2' staged_dyn=%3 staged_optim=%4 "
				       "staged_pacing=%5")
				.arg(QString::fromStdString(staged.bind_ip), QString::fromStdString(staged.ip_family),
				     on_off(staged.dynamic_bitrate), on_off(staged.network_optimizations),
				     on_off(staged.tcp_pacing));
		line += QStringLiteral(" base_bind='%1' base_family='%2' base_dyn=%3 base_optim=%4 base_pacing=%5")
				.arg(QString::fromStdString(base.bind_ip), QString::fromStdString(base.ip_family),
				     on_off(base.dynamic_bitrate), on_off(base.network_optimizations),
				     on_off(base.tcp_pacing));

		/* The read-back of the connection that is up, if one is. An RTMP output is the only endpoint that
		 * carries these keys at all, and an output that was never handed them carries no record - so the
		 * state alone is printed in that case rather than five values that would read as five zeroes
		 * ("no tag" is not "a wrong tag"). */
		StreamDestinationRuntime *runtime = OBSBasic::Get()->RuntimeForId(id);
		if (!runtime || !runtime->isRunning() || !runtime->output) {
			line += QStringLiteral(" wire='(no connection)'");
		} else {
			OBSDataAutoRelease settings = obs_output_get_settings(runtime->output.Get());
			line += QStringLiteral(" wire='%1' wire_bind='%2' wire_family='%3' wire_dyn=%4")
					.arg(QString::fromUtf8(runtime->stateName()),
					     QString::fromUtf8(obs_data_get_string(settings, "bind_ip")),
					     QString::fromUtf8(obs_data_get_string(settings, "ip_family")),
					     on_off(obs_data_get_bool(settings, "dyn_bitrate")));
#ifdef _WIN32
			line += QStringLiteral(" wire_optim=%1 wire_pacing=%2")
					.arg(on_off(obs_data_get_bool(settings, "new_socket_loop_enabled")),
					     on_off(obs_data_get_bool(settings, "low_latency_mode_enabled")));
#else
			line += QStringLiteral(" wire_optim=(not built) wire_pacing=(not built)");
#endif
			/* No closing quote of its own: each value above carries its own pair, and a bare
			 * one at the end reads as an unterminated field to anything parsing the line. */
		}

		ProbeNote(verb, line);
	} else if (verb == "mtvcache") {
		/* The answer cache's state, and the only honest way to reach an expiry: an entry the provider
		 * sent 48 hours ago cannot be summoned by waiting for one, and a product-side knob that reads
		 * a TTL out of a config file would be a setting nobody can see (AGENTS 9.1). So the probe owns
		 * the two actions, and nothing but a step list arms them - a normal session runs neither.
		 *
		 *   mtvcache:              (or show) entries=/ttl= on one line - the count survives closing
		 *                          Settings, which is the fact the cache exists for
		 *   mtvcache:clear         forget every answer (the next automatic ask must dial)
		 *   mtvcache:expire        age every answer past the window without deleting it, so a case can
		 *                          score 'expired' as a state of its own and not as a miss */
		const QString action = arg.isEmpty() ? QStringLiteral("show") : arg.toLower();
		auto &cache = GoLiveConfig::Cache::Instance();
		if (action == QLatin1String("clear"))
			cache.Clear();
		else if (action == QLatin1String("expire"))
			cache.ExpireAll();
		else if (action != QLatin1String("show")) {
			ProbeMiss(step,
				  QStringLiteral("mtvcache action '%1' (expected show, clear or expire)").arg(arg));
			return;
		}
		ProbeNote(verb, "'" + action + "' entries='" + QString::number(cache.Count()) + "' ttl='" +
					QString::number(cache.TtlMs()) + "ms'");
	} else if (verb == "mtvbody") {
		/* The request this card would send, censored by the product's own censor, in counts and not in
		 * bytes.
		 *
		 * WHY A VERB AND NOT A LOG LINE. That body used to be printed at LOG_INFO on every fetch, and
		 * that print is what the log became (see GoLiveAPI_Network.cpp); the property it was gating -
		 * the credential travels in the body and never in the address, and whatever is logged is
		 * censored first (AGENTS 9.3) - still needs a witness, and a case cannot read a line the build
		 * only writes under --debug. So the probe asks the **same builder** the fetch asks
		 * (constructGoLivePostForDestination) for the object and the **same helper** the logger asks
		 * (censoredJson) for the text, and prints what each holds: the field is there, its value is
		 * CENSORED, and the address does not contain the key. The key itself is read here only to
		 * compare against, and never printed - a measurement that leaks what it measured is not a
		 * measurement (AGENTS 8 rule 8). Nothing is sent: building a body is a read. */
		const std::string id = arg.toStdString();
		OBSService service = destinationEdits.createService(id);
		if (!service) {
			ProbeMiss(step,
				  QStringLiteral("mtvbody: destination '%1' has no service to build a request from")
					  .arg(arg));
			return;
		}
		std::vector<OBSCanvasAutoRelease> canvases;
		canvases.emplace_back(obs_get_main_canvas());
		OBSDataAutoRelease service_settings = obs_service_get_settings(service.Get());
		const QString stream_key = QString::fromUtf8(obs_data_get_string(service_settings, "key"));

		/* Round 105: the text is the product's own reader - the one function the inspector window on
		 * the card asks too - so a green here measures the bytes the user is handed and not a second
		 * censor this file could drift from (AGENTS 9.14). `body_bytes` is the length **before**
		 * masking, which is the number that separates "the field is absent" from "the field is
		 * masked" - the pair is the whole censoring property. */
		QString body_error;
		size_t body_bytes = 0;
		const QString body = GoLiveBodyText(id, false, false, body_error, &body_bytes);
		if (body.isEmpty()) {
			ProbeMiss(step, QStringLiteral("mtvbody: destination '%1' has no request to show: %2")
						.arg(arg, body_error));
			return;
		}
		const QString url = QString::fromStdString(destinationEdits.multitrackLadderAddress(id));

		ProbeNote(verb, "'" + arg + "' body_bytes='" + QString::number(body_bytes) + "' censored_bytes='" +
					QString::number(body.toUtf8().size()) + "' authentication_field='" +
					(body.contains(QStringLiteral("\"authentication\"")) ? QStringLiteral("yes")
											     : QStringLiteral("no")) +
					"' authentication_value='" +
					(body.contains(QStringLiteral("CENSORED")) ? QStringLiteral("censored")
										   : QStringLiteral("exposed")) +
					"' address='" + (url.isEmpty() ? QStringLiteral("(none)") : url) +
					"' address_carries_key='" +
					((!stream_key.isEmpty() && url.contains(stream_key)) ? QStringLiteral("yes")
											     : QStringLiteral("no")) +
					"'");
	} else if (verb == "headroom") {
		/* The resize headroom row, on the channel the widget itself answers on (AGENTS 8 rule 2): the entries
		 * the box offers and in what order, whether it takes a keyboard, the size currently committed, the text
		 * the field is holding, whose digits those are, and the sentence the row wrote under itself. The field's
		 * text and the committed pair disagree during a typed edit, and that disagreement IS the measurement;
		 * `mark_shown=` carries the other half of the split the row is built on - the mark that says "this
		 * number is OBS's own" lives in a label BESIDE the field, never inside the string the validator and the
		 * commit read, because this Qt's QLineEdit offers no prefix or suffix (AGENTS 9.14's honesty, checked
		 * against the deployed headers rather than remembered). It is a STATE, not a visibility, and
		 * `mark_in_layout=` beside it is the proof: the mark is painted on and off rather than hidden, because
		 * hiding it collapsed its grid column, resized the combo and dismissed the popup Qt closes when its combo
		 * moves - which is how the row lost the keyboard mid-gesture (the report of 2026-12-13). `combo_geom=` is
		 * the rect no restatement of the row may move, and the `:arrow` step below is what holds it to that.
		 *
		 * `headroom_labels=` is the witness that the codec's two typed rows are genuinely gone from
		 * this form rather than merely never painted: it counts, across the whole dialog, the labels
		 * NVENC gives those two properties. The log carries the removal line naming the encoder and
		 * the key, and the two together separate "this app took them out" from "this plugin never
		 * registered them" - which a row count alone cannot tell apart, and which is how a green
		 * gate once measured a form that had nothing in it. */
		QComboBox *combo = ProbeFind<QComboBox>(this, arg, step);
		if (!combo)
			return;

		/* The caller's own name for this reading, so a script that measures the same row before and
		 * after four picks can tell its lines apart (the tag rule every multi-read verb carries). */
		QString tag = arg2.isEmpty() ? QStringLiteral("read") : arg2;
		/* headroom:<name>:click clicks the field with the left button the way a hand does and reports what
		 * the widget decided. This row's field opens the list on the FIRST click of a visit - a behaviour that
		 * lives inside the field and is invisible from the outside, so the probe has to post the event and ask
		 * the combo whether a popup exists (AGENTS 8: extend the probe rather than admire the code, and
		 * measure on the channel the widget answers on). The popup is closed again here: a step that leaves a
		 * popup up measures nothing after it. */
		if (tag.compare(QLatin1String("click"), Qt::CaseInsensitive) == 0) {
			QLineEdit *edit = combo->lineEdit();
			if (!edit) {
				ProbeMiss(step, "'" + arg + "' has no line edit to press");
				return;
			}
			/* A CLICK is a press AND a release. The first version of this step posted only the press, and that is why
			 * it stayed green over the report of 2026-12-13: the field under test opened its list from INSIDE its
			 * press handler, so the release of the same physical click arrives at a window that did not exist
			 * when the button went down - the popup, which Qt positions with the current row under the
			 * cursor. And QLineEdit hands over the keyboard in its own press handler, so a press the field
			 * swallows to open a list takes no focus at all. Both halves of that report - the mark vanishing
			 * and the field losing the keyboard - live in the release this step never sent, so drive the pair
			 * the way the window system does and print the row's state around each half (AGENTS 8 rule 2: a
			 * half-gesture measures a half-truth). */
			QWidget *rowHost = combo->parentWidget();
			QLabel *mk =
				rowHost ? rowHost->findChild<QLabel *>(combo->objectName() + QStringLiteral("Mark"))
					: nullptr;
			const auto yesNo = [](bool v) {
				return v ? QStringLiteral("yes") : QStringLiteral("no");
			};
			const auto rectText = [](const QRect &r) {
				return QStringLiteral("%1x%2+%3+%4").arg(r.width()).arg(r.height()).arg(r.x()).arg(r.y());
			};
			/* The pair in force, asked of the row itself for the same reason the read verb asks it: a
			 * typed size has no item behind its words, and a click that committed one while the index sat on
			 * some entry would otherwise read as nothing having happened. */
			const auto committed = [rowHost, combo](uint32_t &w, uint32_t &h) {
				if (rowHost && rowHost->property("propHeadroomW").isValid()) {
					w = rowHost->property("propHeadroomW").toUInt();
					h = rowHost->property("propHeadroomH").toUInt();
				} else {
					const QSize pick = combo->currentData().toSize();
					w = static_cast<uint32_t>(qMax(0, pick.width()));
					h = static_cast<uint32_t>(qMax(0, pick.height()));
				}
			};
			ProbeMoveResizeWatcher watcher;
			watcher.installOn(combo);
			if (rowHost)
				watcher.installOn(rowHost);
			if (QWidget *dlg = combo->window())
				watcher.installOn(dlg);
			const QRect geomWas = combo->geometry();
			const bool markWas = mk && mk->property("propHeadroomMarkShown").toBool();
			const int indexWas = combo->currentIndex();
			const QString textWas = edit->text();
			const bool typedWas = rowHost ? rowHost->property("propHeadroomTyped").toBool() : false;
			uint32_t wWas = 0;
			uint32_t hWas = 0;
			uint32_t wNow = 0;
			uint32_t hNow = 0;
			committed(wWas, hWas);
			const QPoint centre(edit->width() / 2, edit->height() / 2);
			const QPointF global = edit->mapToGlobal(centre);
			const bool focusBefore = edit->hasFocus(); /* the state the click must not disturb */
			QMouseEvent press(QEvent::MouseButtonPress, centre, global, Qt::LeftButton, Qt::LeftButton,
					  Qt::NoModifier);
			QApplication::sendEvent(edit, &press);
			/* The popup's own visibility: this Qt's QComboBox carries no isPopupVisible(). */
			QAbstractItemView *list = combo->view();
			const bool opened = list && list->isVisible();
			const bool focused = edit->hasFocus();
			QApplication::processEvents();
			QAbstractItemView *popupView = combo->view();
			if (popupView) {
				/* The popup's own frame is a top-level of its own, and it is the widget that
				 * moves when a restatement pushes the row beneath it. */
				QWidget *pop = popupView->window();
				if (pop)
					watcher.installOn(pop);
			}
			/* The release goes where the window system sends it - to whatever now sits under the
			 * cursor, which after a list opened mid-press may be a ROW of that list rather than the
			 * field the button went down on. Sending it to the field instead would repeat this step's
			 * original mistake: measure the gesture the person did not perform. */
			QWidget *under = QApplication::widgetAt(global.toPoint());
			QWidget *releaseTarget = under ? under : edit;
			const QPoint local = releaseTarget->mapFromGlobal(global.toPoint());
			QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton,
					    Qt::NoModifier);
			QApplication::sendEvent(releaseTarget, &release);
			QApplication::processEvents();
			const QRect geomNow = combo->geometry();
			const bool markNow = mk && mk->property("propHeadroomMarkShown").toBool();
			const int indexNow = combo->currentIndex(); /* what the CLICK reached, before the restore */
			const QString textNow = edit->text();
			const bool typedNow = rowHost ? rowHost->property("propHeadroomTyped").toBool() : false;
			const bool focusAfterClick = edit->hasFocus();
			const bool releaseIntoPopup = (popupView != nullptr) && (releaseTarget != edit) &&
						      popupView->isAncestorOf(releaseTarget);
			const bool popupUpAfterClick = popupView && popupView->isVisible();
			committed(wNow, hNow);
			const char *const landedClass = releaseTarget->metaObject()->className();
			const QString landedName = releaseTarget->objectName();
			/* Leave the row where the step found it: a click that reached a rendition and was left there
			 * would decide the subject of the next step. Restoring the index runs the row's own
			 * restatement, and the head entry commits nothing (it asks who typed these digits first). */
			if (combo->currentIndex() != indexWas)
				combo->setCurrentIndex(indexWas);
			QApplication::processEvents();
			combo->hidePopup(); /* leave nothing up: a step that ends with a popup open measures nothing after it */
			ProbeNote("headroom",
				  QStringLiteral("tag='") + tag + QStringLiteral("' '") + combo->objectName() +
					  "' first_click_opened=" +
					  (opened ? QStringLiteral("yes") : QStringLiteral("no")) +
					  " focus_after_press=" +
					  (focused ? QStringLiteral("yes") : QStringLiteral("no")) +
					  " focus_before_press=" +
					  (focusBefore ? QStringLiteral("yes") : QStringLiteral("no")) +
					  " press_handled=" +
					  QString::number(edit->property("propHeadroomPressHandled").toInt()) +
					  " opens_at_click=" +
					  QString::number(edit->property("propHeadroomOpenedOnClick").toInt()) +
					  " release_seen=" +
					  QString::number(edit->property("propHeadroomReleaseSeen").toInt()) +
					  " release_armed=" +
					  QString::number(edit->property("propHeadroomReleaseArmed").toInt()) +
					  " open_armed=" +
					  QString::number(edit->property("propHeadroomOpenArmed").toInt()) +
					  " popup_after_press=" +
					  (opened ? QStringLiteral("yes") : QStringLiteral("no")) +
					  " view_present=" + (list ? QStringLiteral("yes") : QStringLiteral("no")) +
					  " entries=" + QString::number(combo->count()) +
					  " click_opened=" + yesNo(popupUpAfterClick) + " release_landed='" +
					  QString::fromUtf8(landedClass) +
					  (landedName.isEmpty() ? QString() : QStringLiteral("#") + landedName) + "'" +
					  " release_into_popup=" + yesNo(releaseIntoPopup) + " focus_after_click=" +
					  yesNo(focusAfterClick) + " focus_after_close=" + yesNo(edit->hasFocus()) +
					  " combo_geom_before='" + rectText(geomWas) + "' combo_geom_after='" +
					  rectText(geomNow) + "' moved=" + yesNo(geomWas != geomNow) +
					  " resized=" + yesNo(geomWas.size() != geomNow.size()) +
					  " combo_move_events=" + QString::number(watcher.widgetMoves(combo)) +
					  " combo_resize_events=" + QString::number(watcher.widgetResizes(combo)) +
					  " mark_shown_before=" + yesNo(markWas) + " mark_shown_after=" +
					  yesNo(markNow) + " index_before=" + QString::number(indexWas) +
					  " index_after=" + QString::number(indexNow) +
					  " typed_before=" + yesNo(typedWas) + " typed_after=" + yesNo(typedNow) +
					  " text_before='" + textWas + "' text_after='" + textNow + "'" +
					  " w_before=" + QString::number(wWas) + " h_before=" + QString::number(hWas) +
					  " w_after=" + QString::number(wNow) + " h_after=" + QString::number(hNow) +
					  " restored=" + yesNo(combo->currentIndex() == indexWas));
			return;
		}

		/* headroom:<name>:arrow - the gesture that used to take the keyboard away.
		 *
		 * Arrowing through the list, or typing a size the list already holds, moves the row from "this number
		 * is OBS's" to "this number is mine". That restatement used to hide the (auto) label, which collapsed
		 * its grid column and resized the combo - and Qt dismisses a QComboBox popup the moment its combo moves
		 * or changes size, so the list vanished under the person using it and the field lost focus with it (the
		 * report of 2026-12-13). The mark is painted now rather than shown, so what this step holds the row to
		 * is a GEOMETRIC claim, on two channels: the combo's rect around the gesture (moved= / resized=), and
		 * the Move/Resize events the combo and the row RECEIVED during it (combo_move_events= /
		 * combo_resize_events=), counted by a filter that observes and never consumes. The second is the channel
		 * that survives the harness: a suite run shows its windows without activating them (AGENTS 9.10), so a
		 * Qt::Popup over a window the WM never raised is a poor witness - which is already why the click step
		 * gates the field's DECISION and prints the popup's visibility as a note. QComboBoxPrivateContainer
		 * closes its popup on exactly those two events, so "zero of them" IS the promise, measurable whether or
		 * not the desktop ever drew the list. (The first run of this step earned that lesson by passing moved=no
		 * on a popup that had never opened.)
		 *
		 * mark_shown_before= beside mark_shown_after= is the witness that the flip really happened; a step that
		 * measured a gesture the widget never performed is the green rule 2 forbids. The popup is closed again on
		 * the way out, and so is the row: it returns to the index the step found. */
		if (tag.compare(QLatin1String("arrow"), Qt::CaseInsensitive) == 0) {
			QLineEdit *edit = combo->lineEdit();
			if (!edit) {
				ProbeMiss(step, "'" + arg + "' has no line edit to steer with the keyboard");
				return;
			}
			QWidget *row = combo->parentWidget();
			QLabel *mk = row ? row->findChild<QLabel *>(combo->objectName() + QStringLiteral("Mark"))
					 : nullptr;
			const auto rectText = [](const QRect &r) {
				return QStringLiteral("%1x%2+%3+%4").arg(r.width()).arg(r.height()).arg(r.x()).arg(r.y());
			};
			const auto yesNo = [](bool v) {
				return v ? QStringLiteral("yes") : QStringLiteral("no");
			};

			/* Count what Qt's popup reacts to, on the control, on the row, and on the dialog that hosts them.
			 * The filter is removed by its own destructor when the step returns. */
			ProbeMoveResizeWatcher watcher;
			watcher.installOn(combo);
			watcher.installOn(row);
			if (QWidget *dlg = combo->window())
				watcher.installOn(dlg);

			const QRect geomWas = combo->geometry();
			const int rowHWas = row ? row->height() : 0;
			const bool markWas = mk && mk->property("propHeadroomMarkShown").toBool();
			const int indexWas = combo->currentIndex();

			edit->setFocus();
			combo->showPopup();
			QApplication::processEvents();
			QAbstractItemView *list = combo->view();
			if (list)
				watcher.installOn(list->window() /* the popup container, if one exists yet */);
			const bool opened = list && list->isVisible();

			/* The arrows go where a keyboard's go - and the choice is made by VISIBILITY, not by the view
			 * existing. QComboBox keeps one popup view alive once the box has ever shown it, so a step that sent
			 * its keys to a non-null but HIDDEN view measured nothing at all (measured 2026-12-13 on this step's
			 * first run: index_before=0 index_after=0, and moved=no passed as a green over a gesture that never
			 * happened - the reason the two mark_shown checks sit above the geometric ones). With the list up the
			 * view owns the arrows; with it never drawn, the box handles Down the way a keyboard's Down does -
			 * change the index - and both paths reach the same restatement, which is the subject here. */
			QWidget *keyTarget = opened ? static_cast<QWidget *>(list) : static_cast<QWidget *>(combo);
			for (int i = 0; i < 2; i++) {
				QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
				QKeyEvent up(QEvent::KeyRelease, Qt::Key_Down, Qt::NoModifier);
				QApplication::sendEvent(keyTarget, &down);
				QApplication::sendEvent(keyTarget, &up);
				QApplication::processEvents();
			}

			const QRect geomNow = combo->geometry();
			const int rowHNow = row ? row->height() : 0;
			const bool markNow = mk && mk->property("propHeadroomMarkShown").toBool();
			const bool popupSurvived = list && list->isVisible();
			const bool focusSurvived = edit->hasFocus();
			const bool moved = geomWas != geomNow;
			const bool resized = geomWas.size() != geomNow.size();
			const int indexNow =
				combo->currentIndex(); /* what the KEYS reached, before the restore below */
			combo->hidePopup();
			QApplication::processEvents();
			/* Where the keyboard ended up once the list closed. The complaint of 2026-12-13 was that the field
			 * lost focus along with the popup, and a person who has just chosen a size is about to type - so the
			 * witness is taken after the popup is gone, when the field is the only thing that can hold it. It is
			 * printed, not gated: a window the WM never raised holds no focus for anyone to lose (9.10), so gating
			 * it would dress a desktop reading as a code reading - the mistake the click step documents above. */
			const bool focusAfterClose = edit->hasFocus();

			/* Leave the row where the step found it. This is a measurement, and a measurement that committed the
			 * rendition it arrowed to would decide the subject of the next step - the same reason the click step closes
			 * the popup it opened. Restoring the index runs the row's OWN restatement, and the head entry commits
			 * nothing (commitText asks who typed these digits before it writes a size the row produced). */
			if (combo->currentIndex() != indexWas)
				combo->setCurrentIndex(indexWas);
			QApplication::processEvents();

			ProbeNote("headroom",
				  QStringLiteral("tag='") + tag + QStringLiteral("' '") + combo->objectName() +
					  "' opened=" + yesNo(opened) + " popup_survived=" + yesNo(popupSurvived) +
					  " focused_under_keys=" + yesNo(focusSurvived) +
					  " focus_after_close=" + yesNo(focusAfterClose) + " combo_geom_before='" +
					  rectText(geomWas) + "' combo_geom_after='" + rectText(geomNow) +
					  "' moved=" + yesNo(moved) + " resized=" + yesNo(resized) +
					  " combo_move_events=" + QString::number(watcher.widgetMoves(combo)) +
					  " combo_resize_events=" + QString::number(watcher.widgetResizes(combo)) +
					  " row_move_events=" + QString::number(watcher.widgetMoves(row)) +
					  " row_resize_events=" + QString::number(watcher.widgetResizes(row)) +
					  " win_move_events=" + QString::number(watcher.movesForWindow()) +
					  " win_resize_events=" + QString::number(watcher.resizesForWindow()) +
					  " row_h_before=" + QString::number(rowHWas) + " row_h_after=" +
					  QString::number(rowHNow) + " mark_shown_before=" + yesNo(markWas) +
					  " mark_shown_after=" + yesNo(markNow) + " index_before=" +
					  QString::number(indexWas) + " index_after=" + QString::number(indexNow) +
					  " restored=" + yesNo(combo->currentIndex() == indexWas) + " current='" +
					  combo->currentText() + "' entries=" + QString::number(combo->count()));
			return;
		}

		/* A typed commit asked for in the same step as the reading: headroom:<name>:<tag>=<text>. The text is
		 * typed, not set: setText() moves the widget and emits textChanged but NOT textEdited, and textEdited is
		 * the signal this row reads to learn that the digits came from a person - so a gate that used setText
		 * could put a size in the box and then measure a form that had never been typed into, which is 8 rule
		 * 2's green over a channel the widget does not answer on. Each character arrives as the key event a
		 * keyboard produces, validator included, and Enter closes the edit the way the returnPressed path
		 * does. The dialog's buttons give up the default role for the keystroke exactly as the text: verb does,
		 * or the Enter would press OK and take the step chain down with the dialog. */
		const qsizetype eq = tag.indexOf(QLatin1Char('='));
		if (eq >= 0) {
			const QString want = tag.mid(eq + 1);
			tag = tag.left(eq);
			QLineEdit *edit = combo->lineEdit();
			if (!combo->isEditable() || !edit) {
				ProbeMiss(step, "'" + arg + "' is not an editable box, so it cannot be typed into");
				return;
			}
			/* Where the fingers start. A person reaches a typed size either through an empty box or through a
			 * pick that handed the field over with the whole size selected (restated() does exactly that), so the
			 * probe selects before it types - typing into a field whose cursor sits at the end of "1280x720"
			 * would otherwise produce "1280x72040", which the validator half-accepts and no keyboard can type
			 * (measured 2026-12-13, where the typed case's 4096x2160 arrived as that number). The focus is the
			 * other half of the same fidelity: the click-outside commit belongs to a field that had it. */
			edit->setFocus();
			edit->selectAll();
			for (const QChar &ch : want) {
				const QString one(ch);
				const int key = static_cast<int>(ch.toUpper().unicode());
				QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier, one);
				QKeyEvent up(QEvent::KeyRelease, key, Qt::NoModifier, one);
				QApplication::sendEvent(edit, &down);
				QApplication::sendEvent(edit, &up);
			}
			const auto buttons = findChildren<QPushButton *>();
			QList<QPushButton *> was_default, was_autodefault;
			for (QPushButton *b : buttons) {
				if (b->isDefault())
					was_default.append(b);
				if (b->autoDefault())
					was_autodefault.append(b);
				b->setDefault(false);
				b->setAutoDefault(false);
			}
			QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
			QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
			QApplication::sendEvent(edit, &press);
			QApplication::sendEvent(edit, &release);
			for (QPushButton *b : was_default)
				b->setDefault(true);
			for (QPushButton *b : was_autodefault)
				b->setAutoDefault(true);
		}
		QWidget *rowHost = combo->parentWidget();
		uint32_t committedW = 0;
		uint32_t committedH = 0;
		/* The pair the row committed, asked of the row itself (BuildEncoderHeadroomRow records it there):
		 * a typed size has no item behind its text, so currentData() would answer 0x0 for a reservation
		 * that is very much in force. The item data stays the fallback for a box that records nothing. */
		if (rowHost && rowHost->property("propHeadroomW").isValid()) {
			committedW = rowHost->property("propHeadroomW").toUInt();
			committedH = rowHost->property("propHeadroomH").toUInt();
		} else {
			const QSize pick = combo->currentData().toSize();
			committedW = static_cast<uint32_t>(qMax(0, pick.width()));
			committedH = static_cast<uint32_t>(qMax(0, pick.height()));
		}

		int typedRows = 0;
		/* Whose digits the field is holding, and the number the row displayed as OBS's own - both recorded
		 * by BuildEncoderHeadroomRow on the row widget, so this reads the cell the code decided on rather than
		 * re-deriving it here (AGENTS 8 rule 2, 9.1). The mark label is read by the same name the builder
		 * gave it: the head entry's number is OBS's rather than the person's, and the only honest way to show
		 * that is beside the field - `text()` must stay a bare size, or the commit would read a claim that was
		 * never made. */
		const bool typedByHand = rowHost ? rowHost->property("propHeadroomTyped").toBool() : false;
		QLabel *markLabel = rowHost ? rowHost->findChild<QLabel *>(combo->objectName() + QStringLiteral("Mark"))
					    : nullptr;
		const uint32_t floorW = rowHost ? rowHost->property("propHeadroomFloorW").toUInt() : 0;
		const uint32_t floorH = rowHost ? rowHost->property("propHeadroomFloorH").toUInt() : 0;
		for (const QLabel *lab : findChildren<QLabel *>()) {
			if (lab->text().contains(QStringLiteral("resize headroom"), Qt::CaseInsensitive))
				++typedRows;
		}

		QWidget *host = combo->parentWidget();
		QLabel *note = host ? host->findChild<QLabel *>(combo->objectName() + QStringLiteral("Note")) : nullptr;

		/* Where the form put the row, in the words the placing code itself recorded - placement is a
		 * property of the layout, never of a rect (AGENTS 9.18). OBSPropertiesView::AddConsumerRow sets
		 * these three on the widget it sets into the QFormLayout, so an empty `placement` here means the
		 * row is not a row of the form at all (a consumer that parked it in its own column would read
		 * exactly like this), and `row` is its index among the form's rows. */
		const QString placement = host ? host->property("propPlacement").toString()
					       : QStringLiteral("(no parent)");
		const QString anchor = host ? host->property("propAnchor").toString() : QString();
		const QString anchorLabel = host ? host->property("propAnchorLabel").toString() : QString();
		const QString rowAt = host ? host->property("propRow").toString() : QStringLiteral("-1");

		bool inForm = false;
		for (QWidget *w = host; w && !inForm; w = w->parentWidget()) {
			if (w->objectName() == QLatin1String("PropertiesContainer"))
				inForm = true;
		}

		/* The line edit's own text, carried beside the current text because on an editable box the two can disagree:
 * the fingers can be holding a half-typed size while the committed pair is still the previous one, and a gate
 * that measures a typed value has to see both halves of that fact, not choose between them. */
		QString typed = QStringLiteral("(not editable)");
		if (combo->isEditable() && combo->lineEdit())
			typed = combo->lineEdit()->text();

		/* Every entry, in the order the box shows them. The list is a promise a person can read off the widget, so a
 * gate that wants to hold it needs the words and their order, not only the count (AGENTS 9.14). */
		QStringList entries;
		entries.reserve(combo->count());
		for (int i = 0; i < combo->count(); ++i)
			entries << combo->itemText(i);

		ProbeNote("headroom",
			  QStringLiteral("tag='") + tag + QStringLiteral("' '") + combo->objectName() +
				  "' entries=" + QString::number(combo->count()) + " head='" +
				  (combo->count() ? combo->itemText(0) : QString()) + "'" +
				  " editable=" + (combo->isEditable() ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " current='" + combo->currentText() + "'" + " typed='" + typed + "'" + " mark='" +
				  (markLabel ? markLabel->text() : QString()) + "' mark_shown=" +
				  ((markLabel && markLabel->property("propHeadroomMarkShown").toBool())
					   ? QStringLiteral("yes")
					   : QStringLiteral("no")) +
				  " mark_in_layout=" +
				  ((markLabel && markLabel->isVisible()) ? QStringLiteral("yes")
									 : QStringLiteral("no")) +
				  " combo_geom='" +
				  QStringLiteral("%1x%2+%3+%4")
					  .arg(combo->geometry().width())
					  .arg(combo->geometry().height())
					  .arg(combo->geometry().x())
					  .arg(combo->geometry().y()) +
				  "'" + " focused=" +
				  ((combo->lineEdit() && combo->lineEdit()->hasFocus()) ? QStringLiteral("yes")
											: QStringLiteral("no")) +
				  " typed_state=" + (typedByHand ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " floor='" + QString::number(floorW) + "x" + QString::number(floorH) + "'" +
				  " entries_order='" + entries.join(QLatin1Char('|')) + "'" +
				  " w=" + QString::number(committedW) + " h=" + QString::number(committedH) +
				  " headroom_labels=" + QString::number(typedRows) + " box='" +
				  (host ? host->objectName() : QStringLiteral("(none)")) + "'" +
				  " in_form=" + (inForm ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " placement='" + (placement.isEmpty() ? QStringLiteral("none") : placement) + "'" +
				  " anchor='" + anchor + "' above='" + anchorLabel + "' row=" + rowAt + " note='" +
				  (note ? note->text() : QStringLiteral("(no note widget)")) + "'");
	} else if (verb == "defpane") {
		/* What a pool pane sees, in one line. The def detail is this pane's only job, and its failure
		 * mode is invisible in a geometry dump: a detail column that shows the empty-list hint while a
		 * row is selected can mean a dropped selection, an id the pool does not know, a rebuild that
		 * addressed the other pane, or a detail layout that is not the column on screen. The four
		 * answers printed here - the current row, the id it carries, whether the pool resolves that
		 * id, and how many items the pane's own layout holds - separate the four, and t42 asserts the
		 * resolved case. */
		QListWidget *list = ProbeFind<QListWidget>(this, arg, step);
		if (!list)
			return;
		const auto paneAt = [this, list]() {
			/* A pane has owned two lists since the audio tracks got their own column (2026-12-09): the
			 * video rows and the audio rows are one selection with two homes, so a verb that matched only
			 * `list` could not measure the audio half - and a measurement the probe cannot make is one the
			 * gate cannot make (AGENTS 8 rule 1, which says extend this verb rather than bolt a hook onto
			 * the pane). */
			for (size_t i = 0; i < encoderPoolPanes_.size(); ++i) {
				const EncoderPoolPane &p = encoderPoolPanes_[i];
				if (p.list == list || p.audioList == list)
					return qsizetype(i);
			}
			return qsizetype(-1);
		}();
		if (paneAt < 0) {
			ProbeMiss(step, "'" + list->objectName() + "' is not the list of a pool pane (" +
						QString::number(qsizetype(encoderPoolPanes_.size())) +
						" panes in this dialog)");
			return;
		}
		const EncoderPoolPane &pane = encoderPoolPanes_[size_t(paneAt)];
		const int cur = list->currentRow();
		const QString id = (cur >= 0 && cur < int(list->count()) && list->item(cur))
					   ? list->item(cur)->data(Qt::UserRole).toString()
					   : QString();
		const EncoderPool &pool = destinationEdits.encoderPool();
		const EncoderDef *def = id.isEmpty() ? nullptr : pool.find(id.toStdString());
		QString ids;
		for (size_t i = 0; i < pool.defs().size() && i < 5; ++i)
			ids += (i ? "," : "") + QString::fromStdString(pool.defs()[i].id);
		const QVBoxLayout *lay = pane.detailLayout;
		QString first = QStringLiteral("(no widget in the layout)");
		if (lay) {
			for (int i = 0; i < lay->count(); ++i) {
				const QLayoutItem *it = lay->itemAt(i);
				if (const QWidget *w = it ? it->widget() : nullptr) {
					first = QString::fromUtf8(w->metaObject()->className()) + "(" +
						w->objectName() + ") vis=" + (w->isVisible() ? "yes" : "no");
					break;
				}
			}
		}
		QString note =
			"pane " + QString::number(paneAt) + " rows=" + QString::number(list->count()) +
			" kind=" + ((pane.audioList == list) ? QStringLiteral("audio") : QStringLiteral("video")) +
			" list='" + list->objectName() +
			"' videoRows=" + QString::number(pane.list ? pane.list->count() : -1) +
			" audioRows=" + QString::number(pane.audioList ? pane.audioList->count() : -1) +
			" current=" + QString::number(cur) + " id='" + id +
			"' resolves=" + (def ? QString::fromStdString(def->type) : QStringLiteral("NO")) +
			" poolDefs=" + QString::number(qsizetype(pool.defs().size())) +
			(pool.usable() ? QStringLiteral(" usable=yes") : QStringLiteral(" usable=NO: ")) +
			(pool.usable() ? QString() : QString::fromUtf8(pool.loadError().c_str())) + " firstIds='" +
			ids + "' detailItems=" + QString::number(lay ? lay->count() : -1) + " firstWidget='" + first +
			/* The pane's own uncommitted-work flag (AGENTS 9.12): the dialog's Apply stages exactly the
			 * panes that carry it, so "my edit is in the model" has to be readable **per pane** - one
			 * shared flag used to light the other tab's pane and stage its untouched form with it. Outside
			 * the reasons block, because a pane whose def does not resolve still has a flag worth reading
			 * (it must answer no). */
			"' form_edited='" + QString::fromUtf8(pane.formEdited ? "yes" : "no") + "'";
		/* The reasons the pane computed for the def its row carries. The attribution block shows one
		 * sentence and keeps the rest behind `encoderDefAttributionMore` (the §9.18 height budget), so a
		 * case that wants to know **what the pane worked out** - is this def an override, on which cards,
		 * named by how many slots - cannot read it off the label. Printed here, the state the pane
		 * computed becomes an assertion instead of an inference from encoders.json (AGENTS 9.2: the widget
		 * is the source of truth for what the UI offers; 8 rule 1: a measurement the probe cannot make is
		 * one the gate cannot make). */
		if (def) {
			const EncoderDefReasons r = EncoderDefReasonsFor(*def);
			const auto yn = [](bool v) {
				return v ? QStringLiteral("yes") : QStringLiteral("no");
			};
			const QStringList rs = {
				QStringLiteral("ladder_owned=") + yn(r.ladder_owned),
				QStringLiteral("ladder_row='") + r.ladder_row + QLatin1Char('\''),
				QStringLiteral("override=") + yn(r.ladder_override),
				QStringLiteral("dedicated=") + yn(r.ladder_override_dedicated),
				QStringLiteral("override_cards='") + r.override_cards.join(QStringLiteral(", ")) +
					QLatin1Char('\''),
				QStringLiteral("slots=") + QString::number(r.slot_count),
				QStringLiteral("cards=") + QString::number(r.card_count),
				QStringLiteral("recorder=") + QString::number(r.recorder_slots),
				QStringLiteral("video=") + yn(r.is_video),
				/* The auto-populated audio track: the row a profile audio track produced, which mix
				 * it mirrors, whether it is that mix's VOD copy, and which destinations upload it. These
				 * four are the answer to "is the audio list populated and is it honest" - the count alone
				 * cannot tell a seeded track from a stale one, and `deletable` is what the cleanup sheet
				 * would do with a track the session encodes (AGENTS 9.16). */
				QStringLiteral("profile_track=") + yn(r.profile_track),
				QStringLiteral("track_mix=") + QString::number(r.track_mix),
				QStringLiteral("track_vod=") + yn(r.track_vod),
				QStringLiteral("track_users='") + r.track_cards.join(QStringLiteral(", ")) +
					QLatin1Char('\''),
				QStringLiteral("deletable=") + yn(r.deletable),
			};
			note += QStringLiteral(" reasons{") + rs.join(QStringLiteral(" ")) + QLatin1Char('}');

			/* The live picture override, read from the **model** and not from the row's boxes. A card's
			 * track row and this pane's detail both stage the family through EncoderShapeWriteLiveKeys
			 * and both restate their sentence from the widgets - so a note that names the override proves
			 * a widget moved, not that the definition carries it, and the definition is the thing a
			 * session reads (AGENTS 9.14: gate the artifact, never the line that announces the intent).
			 * The pair armed=/raw= is the reason this line exists: it separates "the write never landed"
			 * from "the entry holds it and the parse dropped it", which no label dump can tell apart. */
			const nlohmann::ordered_json &defRaw = def->raw;
			note += QStringLiteral(" live{armed=") + yn(def->liveShapeOverride) + QStringLiteral(" size=") +
				((def->liveShapeWidth > 0 && def->liveShapeHeight > 0)
					 ? QString::number(def->liveShapeWidth) + QLatin1Char('x') +
						   QString::number(def->liveShapeHeight)
					 : QStringLiteral("(none)")) +
				QStringLiteral(" fps=") +
				((def->liveShapeFpsNum > 0) ? QString::number(def->liveShapeFpsNum) + QLatin1Char('/') +
								      QString::number(def->liveShapeFpsDen)
							    : QStringLiteral("(none)")) +
				QStringLiteral(" scale='") + QString::fromStdString(def->liveShapeGpuScaleType) +
				QLatin1Char('\'') + QStringLiteral(" raw=") +
				yn(defRaw.is_object() && defRaw.contains("live_shape_override")) + QLatin1Char('}');

			/* The property form's own rows. A retired control is removed while the form is built
			 * (EncoderFormProperties, AGENTS 9.2), so "the audio form has no sample-rate row" and
			 * "the lossless form has no bitrate row" are facts about widgets, and the only witness
			 * that settles them is the list of rows the form placed - not the absence of a log line
			 * and not a screenshot of a page scrolled to the top (AGENTS 8 rule 2). The hidden list
			 * is printed beside it because a row that exists and is hidden is a different answer,
			 * and a case that cannot tell them apart would pass on a hidden row (8 rule 3). */
			QWidget *detailHost = pane.detailLayout ? pane.detailLayout->parentWidget() : nullptr;
			const QStringList allRows = ProbeFormRowLabels(detailHost, false);
			const QStringList shownRows = ProbeFormRowLabels(detailHost, true);
			QStringList ghostRows;
			for (const QString &row : allRows) {
				if (!shownRows.contains(row))
					ghostRows.append(row);
			}

			const auto quote = [](const QStringList &list) {
				QString text = list.join(QLatin1Char('|'));
				text.replace(QLatin1Char('\''), QLatin1Char(' ')); // the probe channel quotes with '
				return text;
			};
			note += QStringLiteral(" form_rows='") + quote(shownRows) + QLatin1Char('\'');
			if (!ghostRows.isEmpty())
				note += QStringLiteral(" form_rows_hidden='") + quote(ghostRows) + QLatin1Char('\'');
		}
		ProbeNote(verb, note);
	} else if (verb == "geom") {
		DumpUiGeometry(root, arg.isEmpty() ? QStringLiteral("geom") : arg);
	} else if (verb == "pagegeom") {
		DumpUiGeometry(page, arg.isEmpty() ? QStringLiteral("page") : arg);
	} else if (verb == "find") {
		/* The tag defaults to the widget name, and a step script that measures the same widget twice (before
		 * and after a rebuild) names them apart: find:encoderDefHeader:after.
		 *
		 * Coordinates mean something only inside one window: a widget of a helper window (the encoder
		 * definitions dialog, a destination's tuner) mapped onto the settings page lands outside it, and the
		 * WIDE/BELOW flags of such a line are arithmetic about two windows, not a layout fact about the page.
		 * So the reference is the widget's own window when it is not the page's, and the note says that. */
		if (QWidget *w = ProbeFind<QWidget>(this, arg, step)) {
			QWidget *rel = page;
			if (page && w->window() != page->window()) {
				rel = w->window();
				ProbeNote("find",
					  "'" + arg + "' lives in the window '" + rel->objectName() +
						  "', not on the settings page - its geometry is measured there");
			}
			LogGeomLine(w, rel ? rel : w->window(), arg2.isEmpty() ? arg : arg2);
		}
	} else if (verb == "layout") {
		/* layout:<name>[:<tag>] - the item order of a named widget's layout (see ProbeLayoutOrder):
		 * where a row sits, read from the layout that placed it and not from a rect a collapsed card
		 * body froze. The named widget is usually a card section (destTracks_<id>,
		 * destServiceSection_<id>, destGoLiveSection_<id>). */
		if (QWidget *w = ProbeFind<QWidget>(this, arg, step)) {
			if (!w->layout()) {
				ProbeMiss(step, "layout: '" + arg + "' has no layout to walk");
				return;
			}
			const QString tag = arg2.isEmpty() ? QStringLiteral("layout") : arg2;

			ProbeLayoutOrder(w->layout(), 0, tag);
			ProbeNote(verb, "'" + arg + "' walked, item lines tagged '" + tag + "'");
		}
	} else if (verb == "owner") {
		/* owner:<name>[:<tag>] - which card section holds this widget, and which of that section's rows
		 * it is. The placement questions this page keeps settling at the window ("the cost sentence
		 * belongs at the bottom of Tracks", "the overlay sits under the box it explains") have no answer
		 * in a rect - a collapsed section freezes the geometry of its last open layout (AGENTS 9.18) -
		 * and `layout:` on the section indexes only what its own layout holds, so a row that lives
		 * inside a nested form is invisible to it. So: walk up to the section, then down over its
		 * body's slots, and print both numbers. A case then asserts the section's name (that a row was
		 * MIGRATED, not duplicated) and `of N (last)` (that it sits at the bottom).
		 *
		 * The walk recognises a section by its body's name, not by its type: CardSection declares no
		 * Q_OBJECT - it has no signal or slot, and OBSBasicSettings_Sections.hpp says so - which rules
		 * out qobject_cast and QObject::inherits alike. The body's name is part of that class's
		 * contract (`<base>Toggle_<id>` derives `<base>Body_<id>`), so it is the handle the probe has. */
		if (QWidget *w = ProbeFind<QWidget>(this, arg, step)) {
			QWidget *body = w->parentWidget();
			while (body && !body->objectName().contains(QLatin1String("Body")))
				body = body->parentWidget();
			if (!body) {
				ProbeMiss(step, "owner: '" + arg + "' sits under no card section body");
				return;
			}
			QWidget *frame = body->parentWidget();
			const QString section =
				frame && !frame->objectName().isEmpty()
					? frame->objectName()
					: (body->objectName().isEmpty()
						   ? QString::fromLatin1(body->metaObject()->className())
						   : body->objectName());

			int last = 0;
			int slot = 0;
			if (QLayout *bl = body->layout()) {
				for (int i = 0; i < bl->count(); i++) {
					QLayoutItem *item = bl->itemAt(i);
					if (!item || item->spacerItem())
						continue;
					last++;
					bool holds = false;
					if (QWidget *iw = item->widget())
						holds = (iw == w) || iw->isAncestorOf(w) ||
							ProbeLayoutHoldsWidget(iw->layout(), w);
					else
						holds = ProbeLayoutHoldsWidget(item->layout(), w);
					if (holds)
						slot = last;
				}
			}
			ProbeNote(verb, "'" + arg + "' section='" + section + "' slot=" + QString::number(slot) +
						" of " + QString::number(last) +
						(slot == last && last > 0 ? QStringLiteral(" (last)")
									  : QStringLiteral(" (not last)")));
		}
	} else if (verb == "names") {
		QString line;
		const QList<QWidget *> kids = root ? root->findChildren<QWidget *>() : QList<QWidget *>();
		for (QWidget *w : kids) {
			if (w->objectName().isEmpty())
				continue;
			line += w->objectName();
			if (!w->isVisible())
				line += "(hidden)";
			line += ' ';
		}
		ProbeNote(verb, line.isEmpty()
					? "(no named widget under the page: a probe script needs setObjectName at the "
					  "site that creates it)"
					: line);
	} else if (verb == "data") {
		/* data:<list name>:<row> - what the row carries in Qt::UserRole, which for the encoder panes is the
		 * def id the detail column resolves. A pane whose list shows a def while its detail says "select a
		 * definition" is a row whose payload does not resolve, and only this line separates that from a
		 * rebuild that never ran. An empty name takes the page's first list. */
		QListWidget *list = arg.isEmpty() ? (root ? root->findChild<QListWidget *>() : nullptr)
						  : ProbeList(this, arg, step);
		if (!list) {
			ProbeMiss(step, arg.isEmpty() ? "data: the page has no QListWidget"
						      : "data: no QListWidget named '" + arg + "' in this dialog");
			return;
		}
		const int row = arg2.isEmpty() ? 0 : arg2.toInt();
		QListWidgetItem *item = (row >= 0 && row < int(list->count())) ? list->item(row) : nullptr;
		if (!item) {
			ProbeMiss(step, "data: row " + QString::number(row) + " of '" + list->objectName() + "' (" +
						QString::number(list->count()) + " rows)");
			return;
		}
		ProbeNote(verb, "'" + list->objectName() + "' row " + QString::number(row) + " UserRole='" +
					item->data(Qt::UserRole).toString() + "' text='" + item->text() + "'");
	} else if (verb == "label") {
		/* The FULL text of a named widget. Two channels, printed together: text='..' is what the widget
		 * shows (the geometry table truncates its own text field at 38 characters, this one does not),
		 * full='..' is the widget's tooltip, which for the summary lines of a destination card IS the
		 * un-elided line - ElidedLabel puts it there by contract, because the header line ends with the
		 * number a user compares and therefore elides in the middle. A case that scores wording reads
		 * full='..'. */
		if (QWidget *w = ProbeFind<QWidget>(this, arg, step)) {
			const QString shown = ProbeText(w);
			const QString tip = w->toolTip();
			/* The third channel is the placeholder, which for an editable field IS the contract:
			 * the per-destination ladder address is empty by design and prints the address its service
			 * ships, so "empty means ask there" is scoreable from the widget and not from the code.
			 * Printed for every widget so the line's shape is stable: (n/a) when the widget has no
			 * placeholder at all, (empty) when it has one and it is blank. */
			QString ph = QStringLiteral("(n/a)");
			QString echo = QStringLiteral("(n/a)");
			/* The fourth channel is a choice's entry list, in the order the user reads it, with the
			 * current entry named. The *ranking* of the states is a property of the widget, not of the
			 * model: the endpoint list leads with the state a destination imported from the
			 * single-service layout is in, and a case can only pin that - and the text an entry
			 * carries, which is where "the profile's service (Twitch)" is scored - if the list is
			 * printed. Printed for every widget so the line's shape stays stable: (n/a) when the
			 * widget is not a choice. */
			QString choices = QStringLiteral("(n/a)");
			/* The fifth channel is a checkbox's own state. `check:` answers the question by
			 * pressing, which for this card's gate is a write (it shows the field, takes focus,
			 * and on the way back clears a value) - so a case that scores "the box of a card
			 * that owns nothing starts unticked" has to read it, the way it reads enabled and
			 * visible (AGENTS 9.2). */
			QString checked = QStringLiteral("(n/a)");
			/* Any button's own state - a checkbox's tick, a radio's filled circle, a checkable tool
			 * button's pressed state: QAbstractButton::isChecked() answers all three. A single-choice row
			 * (the card's audio track numbers, round 100) is scoreable only when the box that is
			 * checked can be named AND its siblings can be named as unchecked, which is the row's
			 * exclusivity rule; the channel is read, not pressed, so a button whose press contacts a
			 * provider stays safe to measure (the fetch of a card whose service ships an address). */
			if (const QAbstractButton *btn = qobject_cast<const QAbstractButton *>(w))
				checked = btn->isChecked() ? QStringLiteral("yes") : QStringLiteral("no");
			if (const QComboBox *cb = qobject_cast<const QComboBox *>(w))
				choices = ProbeComboChoices(cb);
			if (const QLineEdit *edit = qobject_cast<const QLineEdit *>(w)) {
				const QString text = edit->placeholderText();
				ph = text.isEmpty() ? QStringLiteral("(empty)") : text;
				/* The echo mode is the field's own statement that it carries a secret; a case that
				 * pins "the key is masked by default" reads it here and nowhere else. */
				echo = edit->echoMode() == QLineEdit::Password ? QStringLiteral("Password")
									       : QStringLiteral("Normal");
			}
			ProbeNote(
				verb,
				"'" + arg + "' text='" + shown + "' full='" + (tip.isEmpty() ? shown : tip) +
					"' placeholder='" + ph + "' echo='" + echo + "' choices='" + choices +
					"' checked='" + checked +
					/* The state channels. A widget the user cannot reach is a widget the user does not have
					 * (AGENTS 9.2), so enablement is scored from the widget and not from the code, and this
					 * verb prints it without pressing - which matters for a button whose press contacts a
					 * provider (the fetch of a card whose service ships an address). */
					"' enabled='" + (w->isEnabled() ? "yes" : "no") + "' visible='" +
					(w->isVisible() ? "yes" : "no") + "'");
		}
	} else if (verb == "grab" || verb == "shot" || verb == "win") {
		QWidget *target = root;
		if (verb == "win")
			target = this;
		else if (verb == "shot") {
			if (QScrollArea *area = OuterScrollArea(root))
				target = area;
		}
		SaveUiGrab(target, dir, arg.isEmpty() ? verb : arg, verb);
	} else if (verb == "w") {
		if (QWidget *w = ProbeFind<QWidget>(this, arg, step))
			SaveUiGrab(w, dir, arg2.isEmpty() ? arg : arg2, verb);
	}
}
/* The verbs below are rooted at the MAIN WINDOW, and they are a function of their own rather than branches
 * of OBSBasicSettings::UiProbeReport for one reason: the step chain is a timer parented to the Settings
 * dialog, so until now the only way to run one of these verbs was to open that dialog. Six cases
 * consequently put a modal Settings page on the developer's desktop to measure a dock, and none of them
 * asserts on anything that page holds (the report of 2026-12-11: "I never see that anything gets changed
 * there"). This is a pure move - no branch below reads the dialog, its ui, its root or probeUiRoot_ - so
 * the dialog's own path keeps the chain that remains in UiProbeReport, dispatched to verbatim.
 *
 * UiProbeMainWindowVerbs is the ONE list of this family: it guards the chain, so a branch added below
 * without its name there is unreachable, and the main-window arm answers MISS for it - never silently
 * nothing (AGENTS 8 rule 2). A new main-window verb therefore goes in both places, and the gate that asks
 * for it is what notices the omission. */
static const QStringList &UiProbeMainWindowVerbs()
{
	static const QStringList verbs = {
		QStringLiteral("mainclick"),   QStringLiteral("mainlabel"),  QStringLiteral("mainlist"),
		QStringLiteral("gridmode"),    QStringLiteral("gridmenu"),   QStringLiteral("griddrag"),
		QStringLiteral("scenemove"),   QStringLiteral("gridmove"),   QStringLiteral("sceneadd"),
		QStringLiteral("folderadd"),   QStringLiteral("folderread"), QStringLiteral("scenegesture"),
		QStringLiteral("gridgesture"), QStringLiteral("main"),       QStringLiteral("dialog"),
		QStringLiteral("maindock"),    QStringLiteral("mainmenu"),   QStringLiteral("mainpick")};
	return verbs;
}

static bool UiProbeMainWindowVerb(const QString &verb, const QString &arg, const QString &arg2, const QString &step,
				  const QString &dir)
{
	if (!UiProbeMainWindowVerbs().contains(verb))
		return false;

	if (verb == "mainclick") {
		/* mainclick:<objectName>[:<tag>] - press one command of the main window, preferring the button of that
		 * name and falling back to the QAction. The fallback is not laziness: a QToolBar makes its own
		 * QToolButton per action and Qt gives that button no object name, so the addressable half of a toolbar
		 * entry is the action (which is why every command this dock owns is a *named* QAction - AGENTS 8 rule 4).
		 *
		 * Queued, for the reason `click:` is queued and the case here proves it: the Scene Grid dock's + opens
		 * the modal name prompt, and a synchronous press parks this step - and every step after it - inside
		 * that dialog with nothing left to answer it. Deferred one turn, the script's next step (dialog:text=)
		 * finds the dialog up and answers it. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;

		const QList<QAbstractButton *> buttons = main->findChildren<QAbstractButton *>(arg);
		QAbstractButton *btn = nullptr;
		for (QAbstractButton *c : buttons) {
			if (c->isVisible()) {
				btn = c;
				break;
			}
		}
		if (!btn && !buttons.isEmpty())
			btn = buttons.first();

		const QList<QAction *> acts = main->findChildren<QAction *>(arg);
		QAction *act = nullptr;
		for (QAction *c : acts) {
			if (c->isVisible() && c->isEnabled()) {
				act = c;
				break;
			}
		}
		if (!act && !acts.isEmpty())
			act = acts.first();

		/* The tag is the step's third part, exactly as mainlabel: takes it - a case reads one row twice by
		 * tagging the two reads, and a note with nothing to grep for looks like a step that never ran (measured
		 * the same day: t94's press line read as missing while the press had run and the dialog after it had
		 * answered). */
		const QString tag = arg2.isEmpty() ? arg : arg2;
		const QString who = step;
		if (btn) {
			QPointer<QAbstractButton> guard(btn);
			QTimer::singleShot(0, main, [guard, arg, who]() {
				if (guard)
					guard->click();
				else
					ProbeMiss(who, "the queued press found the button '" + arg + "' gone");
			});
			ProbeNote(verb, "tag='" + tag + "' queued a press on button '" + arg + "' enabled='" +
						(btn->isEnabled() ? QStringLiteral("yes") : QStringLiteral("no")) +
						"' visible='" +
						(btn->isVisible() ? QStringLiteral("yes") : QStringLiteral("no")) +
						"' text='" +
						btn->text().remove(QLatin1Char('&')).remove(QLatin1Char('\'')) + "'");
		} else if (act) {
			QPointer<QAction> guard(act);
			QTimer::singleShot(0, main, [guard, arg, who]() {
				if (guard)
					guard->trigger();
				else
					ProbeMiss(who, "the queued press found the action '" + arg + "' gone");
			});
			/* What the press will do is read from the action, before it runs: a disabled command queues a press
			 * that Qt drops, and a case that asserted only the effect would blame the effect and not the
			 * enablement (AGENTS 8 rule 2: a green over a channel the widget does not answer on measures
			 * nothing). */
			ProbeNote(verb, "tag='" + tag + "' queued a press on action '" + arg + "' enabled='" +
						(act->isEnabled() ? QStringLiteral("yes") : QStringLiteral("no")) +
						"' visible='" +
						(act->isVisible() ? QStringLiteral("yes") : QStringLiteral("no")) +
						"' text='" +
						act->text().remove(QLatin1Char('&')).remove(QLatin1Char('\'')) + "'");
		} else {
			ProbeMiss(step, "no button or action named '" + arg + "' in the main window");
		}
	} else if (verb == "mainlabel") {
		/* mainlabel:<objectName>[:<tag>] - what a widget of the main window says about itself. `title` is the
		 * half that catches the class of defect this verb was written for: a dock's windowTitle is a locale
		 * key, and a key missing from en-US.ini reaches the screen **verbatim** - the scene grid dock sat
		 * there reading "Basic.Main.SceneGrid" while every grep of the .ui looked correct, because the .ui
		 * is where the key is written and the locale file is where it has to exist. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		QWidget *w = ProbeFind<QWidget>(main, arg, step);
		if (!w)
			return true;
		const QString title = w->property("windowTitle").toString();
		const QString hook = w->property("class").toString();
		const QString tag = arg2.isEmpty() ? arg : arg2;
		QString note = "tag='" + tag + "' '" + w->objectName() + "' widget='" + w->metaObject()->className() +
			       "' title='" + (title.isEmpty() ? QStringLiteral("(none)") : title) + "' text='" +
			       ProbeText(w) + "' hook='" + (hook.isEmpty() ? QStringLiteral("(none)") : hook) +
			       "' enabled='" + (w->isEnabled() ? QStringLiteral("yes") : QStringLiteral("no")) +
			       "' visible='" + (w->isVisible() ? QStringLiteral("yes") : QStringLiteral("no")) + "'";

		/* The buttons a container offers, in the order the user reads them. A dock's toolbar IS that dock's
		 * command surface - the grid dock's row of five is half of what the reference picture shows - and a
		 * button that was never added leaves no other trace: the toolbar is a QToolBar, its buttons are made
		 * by addAction and carry the action's text, so this channel scores the row instead of a grep of the
		 * .ui, which is exactly the read that said the grid toolbar matched the scene dock's while it was
		 * missing the filters entry. */
		const QList<QAbstractButton *> buttons = w->findChildren<QAbstractButton *>();
		if (!buttons.isEmpty()) {
			QString names;
			int shown = 0;
			/* A toolbar is read through its actions and not through the buttons Qt synthesised for them: the
			 * button of an icon-only entry shows no text of its own, while the action carries the label the
			 * user reads (and the separator is an action too, which is why it is skipped rather than counted). */
			if (const QToolBar *bar = qobject_cast<const QToolBar *>(w)) {
				const QList<QAction *> acts = bar->actions();
				for (QAction *act : acts) {
					if (act->isSeparator() || !act->isVisible())
						continue;
					QString label = act->text();
					label.remove(QLatin1Char('&'));
					label.remove(
						QLatin1Char('\'')); // the probe channel quotes with ' (AGENTS 8 rule 9)
					/* The theme hook and the painted colour, per entry (ProbeIconTone). The two luminances
					 * are printed apart on purpose: al= is what the QAction carries, bl= what the button
					 * the user actually sees carries, and a row whose al= is dark while its bl= is bright
					 * (or the other way) names the object the theme did not reach - which is the shape of
					 * "the minus is black in this dock and white in that one". */
					const QString actionHook = act->property("class").toString();
					QWidget *btnW = bar->widgetForAction(act);
					QToolButton *btn = qobject_cast<QToolButton *>(btnW);
					const QString widgetHook = btnW ? btnW->property("class").toString()
									: QString();
					const QIcon painted = btn ? btn->icon() : act->icon();
					names += QLatin1Char('[') + label + QLatin1Char(']') +
						 QStringLiteral("{al=%1 bl=%2 ah=%3 wh=%4}")
							 .arg(ProbeIconTone(act->icon()), ProbeIconTone(painted),
							      actionHook.isEmpty() ? QStringLiteral("-") : actionHook,
							      widgetHook.isEmpty() ? QStringLiteral("-") : widgetHook);
					shown++;
				}
			} else {
				for (QAbstractButton *b : buttons) {
					if (!b->isVisible())
						continue;
					QString label = b->text();
					label.remove(QLatin1Char('&'));
					label.remove(QLatin1Char('\''));
					names += QLatin1Char('[') + (label.isEmpty() ? b->objectName() : label) +
						 QLatin1Char(']');
					shown++;
				}
			}
			note += " buttons=" + QString::number(shown) + " '" + names + "'";
		}

		ProbeNote(verb, note);
	} else if (verb == "mainlist") {
		/* mainlist:<objectName>[:<tag>] - the rows of a main-window list beside the state that makes a list
		 * a grid. A row count alone cannot tell "populated" from "populated wrong", and the grid's whole
		 * history is the second kind: rows exist but flow like icons (no gridSize, uniformItemSizes off),
		 * or they exist at 48 px of reserved icon height (an iconSize the theme's one-line cell cannot
		 * carry), or they exist under a parent that lost the "list-grid" property the theme's item rules
		 * hang off and so paint as plain text. The four are printed with the rows, and each row line carries
		 * its own rect - equal widths across a row is where two columns are read, not guessed. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		QListWidget *list = ProbeFind<QListWidget>(main, arg, step);
		if (!list)
			return true;

		const QWidget *host = list->parentWidget();
		const QSize grid = list->gridSize();
		QSize cell;
		if (list->count() > 0 && list->item(0))
			cell = list->item(0)->sizeHint();
		/* The cell the widget was *asked* for, read off the view: SceneGridList takes its metrics from the
		 * theme through the gridItemWidth/gridItemHeight qproperties, so `wanted=` is the line that tells a
		 * too-narrow dock (cell far below wanted) from a theme that never delivered its numbers (wanted is
		 * the class default, or 0). */
		const SceneGridList *gridList = qobject_cast<const SceneGridList *>(list);
		const bool isGrid = (gridList != nullptr);
		const QString tag = arg2.isEmpty() ? QStringLiteral("list") : arg2;

		/* The tag is printed on the summary and on every row line: a case measures the same list before and
		 * after a pick, and two dumps of one object name are otherwise the same text. */
		ProbeNote(verb,
			  "tag='" + tag + "' list='" + list->objectName() + "' rows=" + QString::number(list->count()) +
				  " view=" + ProbeViewModeName(list->viewMode()) +
				  " size=" + QString::number(list->width()) + "x" + QString::number(list->height()) +
				  " contents=" + QString::number(list->contentsRect().width()) + "x" +
				  QString::number(list->contentsRect().height()) + " scroll=" +
				  QString::number(list->verticalScrollBar()->sizeHint().width()) + " uniform=" +
				  (list->uniformItemSizes() ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " movement=" + ProbeMovementName(list->movement()) +
				  " grid=" + QString::number(grid.width()) + "x" + QString::number(grid.height()) +
				  " cell=" + QString::number(cell.width()) + "x" + QString::number(cell.height()) +
				  (isGrid ? " wanted=" + QString::number(gridList->GetGridItemWidth()) + "x" +
						    QString::number(gridList->GetGridItemHeight())
					  : QStringLiteral(" wanted=(n/a)")) +
				  " host='" + (host ? host->objectName() : QString()) + "' hook='" +
				  (host ? host->property("class").toString() : QString()) +
				  "' selected_row=" + QString::number(list->currentRow()) + " visible='" +
				  (list->isVisible() ? QStringLiteral("yes") : QStringLiteral("no")) + "'");

		for (int i = 0; i < list->count() && i < 16; i++) {
			QListWidgetItem *row = list->item(i);
			if (!row)
				continue;
			const QRect at = list->visualItemRect(row);
			const QSize want = row->sizeHint();
			ProbeNote(verb, QStringLiteral("tag='%1' row %2 '%3' sel=%4 cell=%5x%6 rect=(%7,%8 %9x%10)")
						.arg(tag)
						.arg(i)
						.arg(row->text().left(28).replace(QLatin1Char('\''), QLatin1Char(' ')))
						.arg(row->isSelected() ? QStringLiteral("yes") : QStringLiteral("no"))
						.arg(want.width())
						.arg(want.height())
						.arg(at.x())
						.arg(at.y())
						.arg(at.width())
						.arg(at.height()));
		}
	} else if (verb == "gridmode") {
		/* gridmode:<tag> - both halves of the grid's two views, on one line.
		 *
		 * The pair is the whole reason the verb exists. A mode that switched the rows and left the menu's
		 * check marks behind - or the reverse - is the same defect as the section that reported itself closed
		 * while its rows stayed laid out, and each half asserted alone was green over that (AGENTS 9.19). So
		 * the line carries the widget's mode, the two actions' check states, the order and length of the list the dock
		 * owns, the enablement of the three list edits and of the toolbar's two arrows (a control the user cannot
	 * meaningfully use is a control the user does not have, AGENTS 9.2),
		 * and the hint line, which is the only thing separating an empty manual grid from a broken dock: the
		 * same pixels, and only one of them a product. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		SceneGridList *grid = ProbeFind<SceneGridList>(main, "sceneGrid", step);
		if (!grid)
			return true;

		/* The tag is the verb's ONE argument (gridmode:<tag>), not its second - read from the field the step
		 * parser fills for it. Taking it from arg2 made every call print tag='grid', so a case that asked for
		 * tag='manual-empty' matched nothing and the whole two-view section scored an empty string (measured
		 * 2026-12-10, the run this verb was written for). */
		const QString tag = arg.isEmpty() ? QStringLiteral("grid") : arg;
		const bool manual = (grid->GetMode() == SceneGridList::Mode::Manual);
		const QListWidget *asList = grid;

		/* The order the dock holds itself, beside the counts: rows and a count cannot tell a list that moved
		 * from a list that stood still, and that distinction is exactly what the two orders being independent
		 * asks a gate to score (t92). Printed as names for the same reason gridmove: resolves them - a case lines
		 * them up against a fixture, and the UUIDs are the widget's business, not the assertion's. */
		SceneTree *tree = ProbeFind<SceneTree>(main, "scenes", step);

		QString note = "tag='" + tag + "' mode=" + (manual ? QStringLiteral("manual") : QStringLiteral("all")) +
			       " rows=" + QString::number(asList->count()) +
			       " manual=" + QString::number(grid->ManualSceneUuids().size()) +
			       " selected_row=" + QString::number(asList->currentRow()) +
			       " drops=" + (grid->CanTakeSceneDrops() ? QStringLiteral("yes") : QStringLiteral("no")) +
			       " list=" + (tree ? ProbeGridOrderText(grid, tree, 8) : QStringLiteral("(no tree)"));

		/* Read off the actions, never from the mode: what is scored is the display, and the defect this verb
		 * exists for is a display and a state that disagree. A checkable entry prints its check state, a plain
		 * one its enablement - each is the half the user can actually see. */
		struct GridActionField {
			const char *objectName;
			const char *field;
		};
		const GridActionField actionFields[] = {
			{"sceneGridShowAllAction", "all_checked"},
			{"sceneGridShowManualAction", "manual_checked"},
			{"sceneGridAddCurrentAction", "add_enabled"},
			{"sceneGridRemoveAction", "remove_enabled"},
			{"sceneGridClearAction", "clear_enabled"},
			/* The dock's +. Always enabled (a scene can be added in either view), and read here for the reason the
		 * table exists at all: a command the build never created would otherwise answer nothing, and a state
		 * measured only by the thing it controls cannot be told from a control that was never wired (9.19). */
			{"sceneGridAddAction", "add_scene_enabled"},
			/* The two arrows of the dock's toolbar. Read here as well as by gridmove: their enablement is part of
			 * the mode's display (greyed in the All view, where the grid has no order of its own to move), and a
			 * state that is only ever measured by the thing it controls cannot be told apart from a control that
			 * was never restated (AGENTS 9.19). */
			{"sceneGridUpAction", "up_enabled"},
			{"sceneGridDownAction", "down_enabled"},
		};
		for (const GridActionField &entry : actionFields) {
			QAction *act = ProbeFind<QAction>(main, QLatin1String(entry.objectName), step);
			if (!act)
				continue;
			const bool on = act->isCheckable() ? act->isChecked() : act->isEnabled();
			note += " ";
			note += entry.field;
			note += '=';
			note += (on ? "yes" : "no");
		}
		ProbeNote(verb, note);

		if (QLabel *hint = ProbeFind<QLabel>(main, "sceneGridManualHint", step)) {
			QString text = hint->text();
			text.remove(QLatin1Char('\'')); // the probe channel quotes with ' (AGENTS 8 rule 9)
			ProbeNote(verb, "tag='" + tag + "' hint visible=" +
						(hint->isVisible() ? QStringLiteral("yes") : QStringLiteral("no")) +
						" text='" + text + "'");
		}
	} else if (verb == "gridmenu") {
		/* gridmenu:<all|manual|add|remove|clear>[:<tag>] - press one entry of the grid's right-click menu.
		 *
		 * The **QAction object the menu shows** is triggered, not the slot behind it: this menu is the only
		 * surface a person has for either view, so the gate has to travel the same wire a click travels -
		 * the reason mainmenu: exists beside maindock: (round 161). The note prints the action's enablement
		 * as it was *before* the press, because pressing an entry the user could not press is a measurement
		 * of nothing (AGENTS 8 rule 2: a green over a channel the widget does not answer on). */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;

		struct GridMenuEntry {
			const char *key;
			const char *objectName;
		};
		const GridMenuEntry entries[] = {
			{"all", "sceneGridShowAllAction"},    {"manual", "sceneGridShowManualAction"},
			{"add", "sceneGridAddCurrentAction"}, {"remove", "sceneGridRemoveAction"},
			{"clear", "sceneGridClearAction"},
		};

		const QString tag = arg2.isEmpty() ? arg : arg2;
		for (const GridMenuEntry &entry : entries) {
			if (arg != QLatin1String(entry.key))
				continue;
			QAction *act = ProbeFind<QAction>(main, QLatin1String(entry.objectName), step);
			if (!act)
				return true;
			const bool wasEnabled = act->isEnabled();
			act->trigger();
			ProbeNote(verb, "tag='" + tag + "' '" + act->objectName() + "' enabled_before=" +
						(wasEnabled ? QStringLiteral("yes") : QStringLiteral("no")) +
						" checked=" +
						(act->isChecked() ? QStringLiteral("yes") : QStringLiteral("no")) +
						" checkable=" +
						(act->isCheckable() ? QStringLiteral("yes") : QStringLiteral("no")));
			return true;
		}
		ProbeMiss(step, "gridmenu: '" + arg + "' is not one of all, manual, add, remove, clear");
	} else if (verb == "griddrag") {
		/* griddrag:<name>[+<name>...][:<tag>] - a scene drag from the tree to the grid, through the events Qt
		 * itself sends.
		 *
		 * Why not the handler: the verb before this one called SceneGridList::HandleSceneDrop directly, and it
		 * was **green over a drag that could not land at all** - the bytes were built by the verb and the widget
		 * was called by name, so every link a real drag travels (the model's mimeData(), Qt's decision that a
		 * target may be entered at all, the enter/move/drop chain, and the action the drag finishes with) was
		 * skipped. AGENTS 9.14's defect wearing a test's clothes: the call that asks, measured instead of the
		 * wire that delivers.
		 *
		 * Why not a real QDrag: QDrag::exec() runs its own modal loop, and a step chain that parks inside one has
		 * no later step left to answer it - the trap a modal dialog sets for `apply`. So the verb produces the
		 * bytes with the tree's **own** model (`mimeData()`, pointer blob and scene-names format included),
		 * offers the actions that model offers, and posts QDragEnterEvent/QDragMoveEvent/QDropEvent at the grid's
		 * viewport. Product code from producer to consumer; only the pointer and the cursor stay with the human.
		 *
		 * Each printed field is one link that can fail alone:
		 *   formats= / mime_text=   what the drag carries; the text form is what Qt's own pre-target decode check
		 *                           reads for a view whose model knows only its private list format
		 *   actions=                the model's supportedDragActions(). Copy must be there or the drop cannot
		 *                           answer Copy - and a drop that answers Move deletes the source's rows
		 *   enter= / move= / drop_accepted= / action=  who accepted at each step, and how the drag finished
		 *                        (action= alone cannot answer: QDropEvent carries a default action from its
		 *                        constructor, so only drop_accepted=yes proves the widget itself ran)
		 *   accepts= / viewport_drops= / drop_mode=  the wiring that makes this widget a target at all; the .ui
		 *                           and the constructor both decide these, and uic wins when they disagree
		 *   mode= / manual= / rows= the state the drop was meant to cause
		 *   tree_rows=A->B          equality is the witness that no scene was lost (MoveAction would have
		 *                           deleted the rows the tree handed out) */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		SceneGridList *grid = ProbeFind<SceneGridList>(main, "sceneGrid", step);
		if (!grid)
			return true;
		SceneTree *tree = ProbeFind<SceneTree>(main, "scenes", step);
		if (!tree)
			return true;

		const QString tag = arg2.isEmpty() ? QStringLiteral("drag") : arg2;
		const QStringList names = arg.split(QLatin1Char('+'), Qt::SkipEmptyParts);
		if (names.isEmpty()) {
			ProbeMiss(step, "griddrag: no scene name given (the form is griddrag:<name>[+<name>])");
			return true;
		}

		const int rowsBefore = tree->SceneCount();

		/* The producer, and not a stand-in for it: this is the call QAbstractItemView makes when a drag leaves
		 * the tree, so the pointer blob, the scene-names format and the text form are the ones a real drag
		 * carries. Names the model could not answer for are encoded on top all the same, so the one refusal this
		 * widget still makes is reached through the wire and not through a shortcut around it. */
		QTreeView *treeView = tree->GetTreeView();
		SceneTreeModel *model = nullptr;
		if (treeView) {
			QAbstractItemModel *m = treeView->model();
			if (QAbstractProxyModel *proxy = qobject_cast<QAbstractProxyModel *>(m))
				m = proxy->sourceModel();
			model = qobject_cast<SceneTreeModel *>(m);
		}

		QModelIndexList dragged;
		if (model) {
			std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
				for (int r = 0; r < model->rowCount(parent); ++r) {
					const QModelIndex idx = model->index(r, 0, parent);
					if (!idx.isValid())
						continue;
					if (names.contains(model->data(idx, Qt::DisplayRole).toString()))
						dragged.append(idx);
					else
						walk(idx);
				}
			};
			walk(QModelIndex());
		}

		QMimeData *mime = model ? model->mimeData(dragged) : nullptr;
		if (!mime)
			mime = new QMimeData();
		EncodeObsSceneDragNames(mime, names);

		const qsizetype carried = DecodeObsSceneDragNames(mime).size();
		/* qsizetype, not int: QStringList::size() is a qsizetype, and the narrowing that MSVC accepts is
		 * the -Wshorten-64-to-32 error that kills both macOS legs (AGENTS 3a). */
		const qsizetype mimeFormats = mime->formats().size();
		const bool mimeText = mime->hasText();

		/* The actions the drag offers. Qt takes them from the **model** (supportedDragActions), and a target's
		 * setDropAction() is honoured only for an action on that list - so this one field is the difference
		 * between a drop that references a scene and a drop that deletes it. */
		const Qt::DropActions offered = model ? model->supportedDragActions()
						      : Qt::DropActions(Qt::CopyAction | Qt::MoveAction);

		/* The chain Qt itself walks, delivered to the viewport the mouse would be over. An ignore at enter is
		 * where the "no drop" cursor is born, and the action the drop finishes with is where a Move would be.
		 *
		 * Five arguments each, and no global position: QDragEnterEvent/QDragMoveEvent/QDropEvent lost the
		 * globalPos tail in Qt 6 (the position is local; QDropEvent's sixth argument is a QEvent::Type), so the
		 * shape that reads naturally from the Qt 5 docs does not compile here - read the deployed header. */
		const QPoint local(8, 8);

		QDragEnterEvent enter(local, offered, mime, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(grid->viewport(), &enter);
		const bool entered = enter.isAccepted();

		bool moved = false;
		bool dropped = false;
		Qt::DropAction finished = Qt::IgnoreAction;
		if (entered) {
			QDragMoveEvent move(local, offered, mime, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grid->viewport(), &move);
			moved = move.isAccepted();
			if (moved) {
				QDropEvent drop(local, offered, mime, Qt::LeftButton, Qt::NoModifier);
				QApplication::sendEvent(grid->viewport(), &drop);
				finished = drop.dropAction();
				/* QDropEvent carries a default action from its constructor, so action= alone cannot tell "the
				 * target took the drop as a Copy" from "nobody ever answered the event". isAccepted() is the
				 * half that says the widget ran. */
				dropped = drop.isAccepted();
			}
		}
		delete mime;

		const int rowsAfter = tree->SceneCount();

		auto actionsText = [](Qt::DropActions a) {
			QStringList parts;
			if (a.testFlag(Qt::CopyAction))
				parts << QStringLiteral("Copy");
			if (a.testFlag(Qt::MoveAction))
				parts << QStringLiteral("Move");
			if (a.testFlag(Qt::LinkAction))
				parts << QStringLiteral("Link");
			return parts.isEmpty() ? QStringLiteral("none") : parts.join(QLatin1Char('|'));
		};

		ProbeNote(verb,
			  "tag='" + tag + "' asked=" + QString::number(names.size()) +
				  " carried=" + QString::number(carried) + " formats=" + QString::number(mimeFormats) +
				  " mime_text=" + (mimeText ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " actions=" + actionsText(offered) +
				  " enter=" + (entered ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " move=" + (moved ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " drop_accepted=" + (dropped ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " action=" + actionsText(finished) + " mode=" +
				  (grid->GetMode() == SceneGridList::Mode::Manual ? QStringLiteral("manual")
										  : QStringLiteral("all")) +
				  " accepts=" +
				  (grid->CanTakeSceneDrops() ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " viewport_drops=" +
				  (grid->viewport()->acceptDrops() ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " drop_mode=" + QString::number(int(grid->dragDropMode())) +
				  " manual=" + QString::number(grid->ManualSceneUuids().size()) +
				  " rows=" + QString::number(grid->count()) +
				  " tree_rows=" + QString::number(rowsBefore) + "->" + QString::number(rowsAfter));
	} else if (verb == "scenemove") {
		/* scenemove:<up|down|top|bottom>[+<scene name>][:<tag>] - one of the Scenes dock's Order commands
		 * (Edit > Order > Move Up / Move Down / Move To Top / Move To Bottom - the only surfaces for scene
		 * order besides the Scenes dock's toolbar: these two QActions carry no shortcut, and the hotkey list has
		 * no scene-move id), beside the read of the tree that
		 * says whether the command was exercised at all.
		 *
		 * Why it exists: the four reorder functions asked a QStandardItem for its parent and then
		 * dereferenced the answer, and QStandardItem::parent() is **null** for a child of the invisible root -
		 * which is every scene that is not inside a folder. Move Down on a plain scene crashed the app:
		 * c0000005 in qt6gui.dll with obs64.exe!SceneTree::MoveSceneDown+0xaa as the caller (crash report
		 * 2026-12-10 17-42-10). A gate that moved a scene sitting **in a folder** could never have seen it, so
		 * top_level= is printed and asserted - it says the command ran against the shape that used to die.
		 *
		 * Pressed through the QAction rather than the slot, per gridmenu:'s rule (AGENTS 8 rule 2): that is the
		 * user's own wire, which also saves the collection and refreshes the multiview, and enabled_before=
		 * rides along because a trigger on a greyed action measures nothing. rows=A->B equality is the rest of
		 * the story (the row takeRow() lifted out has to come back), and moved=no is honest for the ends -
		 * moving the bottom scene down is a no-op - so a case drives a direction with somewhere to go. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		SceneTree *tree = ProbeFind<SceneTree>(main, "scenes", step);
		if (!tree)
			return true;

		const QString tag = arg2.isEmpty() ? QStringLiteral("move") : arg2;
		const QStringList parts = arg.split(QLatin1Char('+'), Qt::SkipEmptyParts);
		const QString dir = parts.value(0).toLower();

		/* Only two of the four commands have a QAction to press, and pressing a plausible-but-wrong one would measure
		 * another dock entirely. actionSceneUp / actionSceneDown are the menubar's Edit > Order entries
		 * (they carry no shortcut, and the hotkey list registers no scene-move id - the two dock toolbars are the
		 * rest of the surface), auto-connected to OBSBasic::on_actionSceneUp_triggered /
		 * on_actionSceneDown_triggered - the pair the crash came through, and the pair the **Scene Grid** dock's
		 * toolbar also used to carry until its own arrows were built (see the gridmove verb below: two docks
		 * sharing one reorder action is one order with two faces). The scenes dock's Move To Top /
		 * Move To Bottom are **not** ui->actionMoveToTop / actionMoveToBottom: those belong to the Sources
		 * dock and reorder a scene *item* (OBSBasic::on_actionMoveToTop_triggered ->
		 * MoveSceneItem(OBS_ORDER_MOVE_TOP), frontend/widgets/OBSBasic_SceneItems.cpp), so a gate that
		 * pressed them would report the scene order unchanged while it shuffled the sources of the current
		 * scene. The scene-level pair lives in OBSBasic::MoveSceneToTop / MoveSceneToBottom, wired only into
		 * the scenes dock's context menu, whose QMenu is built inside the popup handler - no persistent
		 * QAction exists to find, so those two run the tree's own call and say so with via=direct. A named
		 * action missing at runtime (a .ui rename) likewise lands on via=direct, which is what makes that a
		 * red instead of a silent widening. */
		static const struct {
			const char *dir;
			const char *action;
		} kMoves[] = {{"up", "actionSceneUp"},
			      {"down", "actionSceneDown"},
			      {"top", nullptr},
			      {"bottom", nullptr}};
		const char *actionName = nullptr;
		for (const auto &m : kMoves) {
			if (dir == QLatin1String(m.dir)) {
				actionName = m.action;
				break;
			}
		}
		if (dir != QLatin1String("up") && dir != QLatin1String("down") && dir != QLatin1String("top") &&
		    dir != QLatin1String("bottom")) {
			ProbeMiss(step, "scenemove: unknown direction '" + dir + "' (up|down|top|bottom)");
			return true;
		}

		obs_scene_t *scene = nullptr;
		const QString wanted = parts.value(1);
		if (!wanted.isEmpty()) {
			/* Name it, so the step does not depend on where a previous click left the selection. */
			tree->EnumerateScenes([&](const QString &sceneName, obs_scene_t *found) {
				if (!scene && sceneName == wanted)
					scene = found;
			});
			if (!scene) {
				ProbeMiss(step, "scenemove: no scene named '" + wanted + "' in this collection");
				return true;
			}
			tree->SetCurrentScene(scene);
		} else {
			scene = tree->GetCurrentScene();
		}
		if (!scene) {
			ProbeMiss(step, "scenemove: the tree has no current scene to move (name one with +<scene>)");
			return true;
		}

		const QString name = QString::fromUtf8(obs_source_get_name(obs_scene_get_source(scene)));

		/* The order a person sees is the view's model - the search filter that sits above the item model -
		 * and only its top level: a scene that lives in a folder is not in this list, and that is exactly the
		 * distinction the crash hangs on. */
		QTreeView *view = tree->GetTreeView();
		QAbstractItemModel *vm = view ? view->model() : nullptr;
		auto topOrder = [vm](int cap) {
			if (!vm)
				return QStringLiteral("(no view model)");
			QStringList all;
			const qsizetype n = vm->rowCount();
			for (qsizetype i = 0; i < n; ++i)
				all << vm->index(int(i), 0).data(Qt::DisplayRole).toString();
			QString shown = all.mid(0, cap).join(QLatin1Char('|'));
			if (n > cap)
				shown += QStringLiteral("...");
			return shown;
		};
		auto topPos = [vm](const QString &needle) {
			if (!vm)
				return qsizetype(-1);
			const qsizetype n = vm->rowCount();
			for (qsizetype i = 0; i < n; ++i) {
				if (vm->index(int(i), 0).data(Qt::DisplayRole).toString() == needle)
					return i;
			}
			return qsizetype(-1);
		};

		const int rowsBefore = tree->SceneCount();
		const qsizetype posBefore = topPos(name);
		const QString before = topOrder(8);

		QAction *move = actionName ? main->findChild<QAction *>(QLatin1String(actionName)) : nullptr;
		const bool hasAction = (move != nullptr);
		const QString via = hasAction ? QStringLiteral("action") : QStringLiteral("direct");
		if (move) {
			move->trigger();
		} else {
			/* The command has no persistent QAction (top/bottom), or the named one has gone: run the tree's
			 * and print which wire was used - a silent substitution would read as a pass over the path the
			 * user actually takes. */
			/* via was already decided from hasAction above; this branch is the direct wire */
			if (dir == QLatin1String("up"))
				tree->MoveSceneUp(scene);
			else if (dir == QLatin1String("down"))
				tree->MoveSceneDown(scene);
			else if (dir == QLatin1String("top"))
				tree->MoveSceneToTop(scene);
			else
				tree->MoveSceneToBottom(scene);
		}

		const int rowsAfter = tree->SceneCount();
		const qsizetype posAfter = topPos(name);
		obs_scene_t *stillCurrent = tree->GetCurrentScene();
		const QString currentName =
			stillCurrent ? QString::fromUtf8(obs_source_get_name(obs_scene_get_source(stillCurrent)))
				     : QStringLiteral("(none)");

		ProbeNote(verb,
			  "tag='" + tag + "' dir=" + dir + " scene='" + name + "' via=" + via + " action=" +
				  (actionName ? QString::fromLatin1(actionName) : QStringLiteral("(none)")) +
				  " enabled_before=" +
				  (hasAction ? (move->isEnabled() ? QStringLiteral("yes") : QStringLiteral("no"))
					     : QStringLiteral("n/a")) +
				  " top_level=" + (posBefore >= 0 ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " pos=" + QString::number(posBefore) + "->" + QString::number(posAfter) +
				  " moved=" + (posBefore != posAfter ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " rows=" + QString::number(rowsBefore) + "->" + QString::number(rowsAfter) +
				  " current='" + currentName + "' before=" + before + " after=" + topOrder(8));
	} else if (verb == "gridmove") {
		/* gridmove:<up|down>[+<cell name>][:<tag>] - press the Scene Grid dock's **own** arrow, the QAction in
		 * its toolbar, naming the cell to highlight first so the step does not depend on where a previous click
		 * left it.
		 *
		 * Why this verb exists: the grid dock's toolbar carried ui->actionSceneUp / actionSceneDown - the
		 * **Scenes dock's** commands - so the two arrows sitting under a grid that has an order of its own
		 * reordered the tree, and the report of 2026-12-10 reads "it reorders them also in the scene tree dock
		 * even though I never clicked anything there". Independence is a relation between two surfaces, so the
		 * note prints **both** orders around one press: a coupling that ever comes back shows up as the half
		 * that had to stand still having moved, which no single-sided read of the grid would ever show.
		 *
		 * There is no direct-call fallback here, unlike scenemove's top/bottom: pressing the tree's action or
		 * calling the widget's method would be pressing a different thing than the user does, and the whole
		 * point of the verb is which wire the dock's button is wired to. A missing action answers MISS. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;

		SceneGridList *grid = ProbeFind<SceneGridList>(main, "sceneGrid", step);
		if (!grid)
			return true;

		SceneTree *tree = ProbeFind<SceneTree>(main, "scenes", step);
		if (!tree)
			return true;

		const QStringList parts = arg.split(QLatin1Char('+'), Qt::SkipEmptyParts);
		const QString dir = parts.value(0).toLower();
		const bool up = (dir == QLatin1String("up"));
		if (!up && dir != QLatin1String("down")) {
			ProbeMiss(step, "gridmove: unknown direction '" + dir + "' (up|down)");
			return true;
		}
		const QString tag = arg2.isEmpty() ? dir : arg2;

		/* The cell the arrow will move is the current one - the same rule the menu's Remove follows. Name it and
		 * the step says which cell it means without a mouse; leave it out and the highlight a previous step or a
		 * click left behind is the subject. */
		const QString wanted = parts.value(1);
		if (!wanted.isEmpty()) {
			QListWidgetItem *cell = nullptr;
			for (int i = 0; i < grid->count(); i++) {
				QListWidgetItem *row = grid->item(i);
				if (row && row->text() == wanted) {
					cell = row;
					break;
				}
			}
			if (!cell) {
				ProbeMiss(step, "gridmove: the grid has no cell named '" + wanted + "'");
				return true;
			}
			grid->setCurrentItem(cell);
		}
		QListWidgetItem *subject = grid->currentItem();
		const QString cellLabel = subject ? subject->text() : QStringLiteral("(none)");
		/* Both orders are read on either side of the one press below: the grid's own list (ProbeGridOrderText,
		 * the synchronous truth) and the tree's top-level rows - the half that has to stand still while this
		 * dock's arrow is pressed, and the reason the verb prints two orders instead of one. */

		/* The tree's order, top level only, read off the view's model exactly as scenemove reads it - this is the
		 * half that must stand still while this dock's arrow is pressed. */
		QTreeView *view = tree->GetTreeView();
		QAbstractItemModel *vm = view ? view->model() : nullptr;
		auto topOrder = [vm](int cap) {
			if (!vm)
				return QStringLiteral("(no view model)");
			QStringList all;
			const qsizetype n = vm->rowCount();
			for (qsizetype i = 0; i < n; ++i)
				all << vm->index(int(i), 0).data(Qt::DisplayRole).toString();
			QString shown = all.mid(0, cap).join(QLatin1Char('|'));
			if (n > cap)
				shown += QStringLiteral("...");
			return shown;
		};

		const QString gridBefore = ProbeGridOrderText(grid, tree, 8);
		const QString treeBefore = topOrder(8);
		const int cellsBefore = grid->count();

		const QString wantedAction = up ? QStringLiteral("sceneGridUpAction")
						: QStringLiteral("sceneGridDownAction");
		QAction *act = main->findChild<QAction *>(wantedAction);
		if (!act) {
			ProbeMiss(step, "gridmove: the main window has no QAction named '" + wantedAction + "'");
			return true;
		}

		const bool enabledBefore = act->isEnabled();
		/* Read before the press: RestateSceneGridMode runs from the list-change handler the press itself
		 * triggers, so the sentence that describes this press is the one that stood on screen when the finger
		 * arrived - reading it afterwards would print the reason for the state the move just created. */
		const QString tip = act->toolTip();

		act->trigger();

		const QString gridAfter = ProbeGridOrderText(grid, tree, 8);
		const QString treeAfter = topOrder(8);
		const int cellsAfter = grid->count();

		ProbeNote(verb,
			  "tag='" + tag + "' dir=" + dir + " cell='" + cellLabel + "' action=" + act->objectName() +
				  " via=action enabled_before=" +
				  (enabledBefore ? QStringLiteral("yes") : QStringLiteral("no")) + " mode=" +
				  (grid->GetMode() == SceneGridList::Mode::Manual ? QStringLiteral("manual")
										  : QStringLiteral("all")) +
				  " moved=" + (gridBefore != gridAfter ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " tree_moved=" +
				  (treeBefore != treeAfter ? QStringLiteral("yes") : QStringLiteral("no")) +
				  " grid=" + gridBefore + "->" + gridAfter + " tree=" + treeBefore + "->" + treeAfter +
				  " cells=" + QString::number(cellsBefore) + "->" + QString::number(cellsAfter) +
				  " manual=" + QString::number(grid->ManualSceneUuids().size()) + " tip='" + tip + "'");
	} else if (verb == "sceneadd" || verb == "folderadd" || verb == "folderread") {
		/* Create a scene or a folder through the Scenes dock's own commands and print where the row
		 * landed. The rule, every field, and why a harness may not lean on the product's create-the-path
		 * behaviour are in ProbeSceneAddStep; the case that reads them is t95-folder-new-item-placement. */
		ProbeSceneAddStep(verb, arg, arg2, step);
	} else if (verb == "scenegesture" || verb == "gridgesture") {
		/* A whole mouse gesture at one of the two scene surfaces, and the verdict on whether it switched
		 * the program scene. The product rule, the modes and the meaning of every field are in
		 * ProbeSceneGestureStep above; the case that reads them is t93-click-vs-drag. */
		ProbeSceneGestureStep(verb, arg, arg2, step);
	} else if (verb == "main") {
		/* main:<objectName>[:<file>] - the pixels of one named widget of the main window. grab() renders the
		 * widget itself, so a run whose window never came forward still produces the real layout, and a
		 * dock's whole content - rows the viewport hides included - is in the picture. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		if (QWidget *w = ProbeFind<QWidget>(main, arg, step))
			SaveUiGrab(w, dir, arg2.isEmpty() ? arg : arg2, verb);
	} else if (verb == "dialog") {
		/* dialog:text=<value> / dialog:accept / dialog:reject - answer the modal dialog that is up.
		 * A probe that creates a definition has to get past its name prompt, and the name typed there is
		 * the value the case asserts, so the run answers the real dialog instead of fabricating a
		 * definition. The dialog's WINDOW TITLE is printed - that is how a run tells the name prompt from
		 * the codec prompt, since "asks only for the name" is a fact about which dialog appeared - and the
		 * field's content before the write, which is the prefill. */
		QWidget *modal = QApplication::activeModalWidget();
		if (!modal) {
			ProbeMiss(step, "dialog: no modal dialog is up");
			return true;
		}
		if (qobject_cast<OBSBasicSettings *>(modal)) {
			/* A prompt is a prompt because it is NOT the window the probe is standing on. The
			 * Settings dialog is itself modal, its title is the app's own "Settings", and it does
			 * carry a QLineEdit somewhere - so the text branch would find a field, type into it and
			 * call accept(), which is the OK button: the dialog closes, the step chain dies with its
			 * host, and every step after this one is scored on a state the run never reached. Refuse
			 * loudly instead (AGENTS 8 rule 2) - and note that the chain dispatches this family once
			 * precisely so this branch is not reachable by a doubled step. */
			ProbeMiss(step, "dialog: the active modal is the Settings dialog itself - the probe "
					"never answers the window it runs on");
			return true;
		}
		QDialog *box = qobject_cast<QDialog *>(modal);
		const QString title = modal->windowTitle();
		/* A value with a colon of its own (a URL, a key) arrives in two pieces from the step parser, so
		 * rejoin them: the verb's own boundary is the first colon, everything after it is the value. */
		const QString value = arg2.isEmpty() ? arg : arg + QLatin1String(":") + arg2;
		if (value == QLatin1String("accept") || value == QLatin1String("reject")) {
			if (!box) {
				ProbeMiss(step,
					  "the active modal widget '" + modal->objectName() + "' is not a QDialog");
				return true;
			}
			if (value == QLatin1String("accept"))
				box->accept();
			else
				box->reject();
			ProbeNote(verb, value + " on '" + title + "'");
		} else if (value.startsWith(QLatin1String("text="))) {
			const QString typed = value.mid(5);
			QLineEdit *edit = modal->findChild<QLineEdit *>();
			if (!edit || !box) {
				ProbeMiss(step, "the modal '" + title + "' has no line edit to type into");
				return true;
			}
			const QString prefill = edit->text();
			edit->setText(typed);
			box->accept();
			ProbeNote(verb, "typed '" + typed + "' into '" + title + "' (prefill was '" + prefill +
						"') and accepted");
		} else if (value.startsWith(QLatin1String("button="))) {
			/* Press the modal's button whose text matches, the way a hand does it. A
			 * QMessageBox::question with Yes|No answers nothing on accept(): QDialog::accept() runs
			 * done(QDialogButtonBox::Ok), and the static question() returns that result verbatim as a
			 * StandardButton - 1 is neither Yes (0x4000) nor No (0x10000), so a handler that compares
			 * the answer against Yes takes the refusal branch. The def pane's Apply asks exactly that
			 * question for a provider's ladder row, so a probe that means "the user said yes" has to
			 * press the button: this is the channel that separates the accepted edit from the refused
			 * one (the NVENC preset report of 2026-11-25). The button list is printed on both the note
			 * and the miss, so a run says which prompt it stood in front of. */
			const QString wanted = value.mid(7);
			const auto buttons = modal->findChildren<QAbstractButton *>();
			if (buttons.isEmpty()) {
				ProbeMiss(step, "the modal '" + title + "' has no button to press");
				return true;
			}
			QStringList texts;
			QAbstractButton *hit = nullptr;
			/* Qt's standard button texts carry a mnemonic - "&Yes", "&No" - so the match strips the
			 * ampersand from both sides: the word a case writes is the word the user reads. */
			const QString wantedName = QString(wanted).remove(QLatin1Char('&'));
			for (auto *b : buttons) {
				texts << b->text();
				const QString name = b->text().remove(QLatin1Char('&'));
				if (!hit && name.compare(wantedName, Qt::CaseInsensitive) == 0)
					hit = b;
			}
			if (!hit) {
				ProbeMiss(step, "'" + wanted + "' is not a button of the modal '" + title +
							"' (its buttons: " + texts.join(QStringLiteral(" | ")) + ")");
				return true;
			}
			hit->click();
			ProbeNote(verb, "pressed '" + hit->text() + "' on '" + title +
						"' (its buttons: " + texts.join(QStringLiteral(" | ")) + ")");
		} else {
			ProbeMiss(step,
				  "unknown dialog argument '" + value + "' (text=..., accept, reject, button=...)");
		}
	} else if (verb == "maindock") {
		/* maindock:<objectName>[:show|hide|toggle] - open or close a dock of the main window through
		 * QDockWidget::setVisible. This is NOT the Docks menu's path - that is mainmenu below: the menu triggers
		 * the toggleViewAction, whose slot setupDockAction wires behind a QSignalBlocker over the dock, so it
		 * emits no visibilityChanged and this emits it. A dock that fills itself in on that signal is therefore
		 * full under this verb and blank under the menu, and measuring only this one is what let the scene grid
		 * ship empty with a green gate (2026-12-10). The default is show,
		 * because the case that asks about a dock wants it open. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		QDockWidget *dock = ProbeFind<QDockWidget>(main, arg, step);
		if (!dock)
			return true;
		const QString ask = arg2.isEmpty() ? QStringLiteral("show") : arg2;
		bool want = true;
		if (ask == QLatin1String("hide")) {
			want = false;
		} else if (ask == QLatin1String("toggle")) {
			want = !dock->isVisible();
		} else if (ask != QLatin1String("show")) {
			ProbeMiss(step, "maindock: '" + ask + "' is not show, hide or toggle");
			return true;
		}
		dock->setVisible(want);
		ProbeNote(verb, "'" + dock->objectName() + "' is now " +
					(want ? QStringLiteral("shown") : QStringLiteral("hidden")) + " title='" +
					dock->windowTitle() + "'");
	} else if (verb == "mainmenu") {
		/* mainmenu:<objectName>[:<tag>] - open or close a dock by triggering its toggleViewAction, which is what
		 * the Docks menu and the View menu do. Not a synonym for maindock: setupDockAction
		 * (frontend/widgets/OBSBasic_Docks.cpp) runs that path inside a QSignalBlocker over the dock, so it emits
		 * no visibilityChanged at all. A dock that builds its content on that signal is full under maindock and
		 * BLANK under mainmenu - the difference between what a gate measured and what a person saw when the scene
		 * grid was reported empty (2026-12-10). trigger(), not setData: the menu's own connection is the thing
		 * under test. The row count of the list inside the dock rides along, because "it opened" and "it opened
		 * and holds the scenes" are two facts and only the second is visible to the user. */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		QDockWidget *dock = ProbeFind<QDockWidget>(main, arg, step);
		if (!dock)
			return true;
		QAction *toggle = dock->toggleViewAction();
		if (!toggle) {
			ProbeMiss(step, "mainmenu: '" + dock->objectName() + "' has no toggleViewAction to trigger");
			return true;
		}

		const bool before = dock->isVisible();
		toggle->trigger();

		QString rows = QStringLiteral("(no list in this dock)");
		if (QListWidget *list = dock->findChild<QListWidget *>())
			rows = QString::number(list->count());
		ProbeNote(verb, "tag='" + arg2 + "' '" + dock->objectName() + "' menu-toggled: visible " +
					(before ? QStringLiteral("yes") : QStringLiteral("no")) + " -> " +
					(dock->isVisible() ? QStringLiteral("yes") : QStringLiteral("no")) +
					" title='" + dock->windowTitle() + "' rows=" + rows);
	} else if (verb == "mainpick") {
		/* mainpick:<objectName>:<row> - choose a row of a main-window list the way a click does, and print
		 * both sides of the wiring in one line. A grid that highlights a cell while the program still shows
		 * the old scene is the failure this verb exists for, and it is invisible from either side alone: the
		 * grid's own row is half the answer, the scene the tree now calls current is the other half, read
		 * from the tree that owns the selection - the object the click writes to (AGENTS 9.1: a test surface
		 * that prints both views is what makes a pair checkable instead of plausible). */
		QWidget *main = ProbeMainWindow(step);
		if (!main)
			return true;
		QListWidget *list = ProbeFind<QListWidget>(main, arg, step);
		if (!list)
			return true;
		const int row = arg2.toInt();
		if (row < 0 || row >= list->count()) {
			ProbeMiss(step, "mainpick: row " + arg2 + " of '" + list->objectName() + "' (" +
						QString::number(list->count()) + " rows)");
			return true;
		}
		QListWidgetItem *item = list->item(row);
		list->setCurrentItem(item);
		list->scrollToItem(item);

		SceneTree *tree = main->findChild<SceneTree *>();
		QString treeCurrent = QStringLiteral("(no scene tree)");
		if (tree) {
			obs_scene_t *scene = tree->GetCurrentScene();
			obs_source_t *source = scene ? obs_scene_get_source(scene) : nullptr;
			treeCurrent = source ? QString::fromUtf8(obs_source_get_name(source))
					     : QStringLiteral("(none)");
		}
		ProbeNote(verb, "'" + list->objectName() + "' row " + arg2 + " '" + (item ? item->text() : QString()) +
					"' selected; grid_current_row=" + QString::number(list->currentRow()) +
					" tree_current='" + treeCurrent + "'");
	}

	return true;
}

/* One step of a probe script, split the one way both engines read it. There are two chains now (the dialog's
 * and the main window's), and a script must mean the same thing in either: the day the two split a verb
 * differently, a step works on one arm and silently means something else on the other. The rule the split
 * keeps: only the FIRST colon after the verb is a field boundary, because a value - a stream key, a server URL -
 * carries colons of its own and text:server:rtmp://x/y has to arrive whole. */
struct ProbeStepSplit {
	QString text;
	QString verb;
	QString rest;
	QString arg;
	QString arg2;
};

static ProbeStepSplit SplitProbeStep(const QString &entry)
{
	ProbeStepSplit s;
	s.text = entry.trimmed();
	const qsizetype colon = s.text.indexOf(QLatin1Char(':'));
	s.verb = colon < 0 ? s.text : s.text.left(colon);
	s.rest = colon < 0 ? QString() : s.text.mid(colon + 1);
	/* A two-part verb (pick:encoderDefsList:1, combo:name:text, w:name:file) splits its argument once more. */
	const qsizetype cut = s.rest.indexOf(QLatin1Char(':'));
	s.arg = cut < 0 ? s.rest : s.rest.left(cut);
	s.arg2 = cut < 0 ? QString() : s.rest.mid(cut + 1);
	return s;
}

/* The step engine: one verb per step, the steps chained on timers of this dialog. The chain is a member of
 * the dialog, so a dialog that goes away mid-run (close:, a modal box Apply raised, the user) stops dead
 * instead of firing into a destroyed widget tree. A run that needs no dialog chains on the main window
 * instead - RunMainWindowProbe, below - and shares this file's split so the two cannot disagree. */
void OBSBasicSettings::RunUiProbe(const QStringList &steps, int index, const QString &dir, int delayMs)
{
	if (index >= steps.size()) {
		ProbeNote("done", QString::number(steps.size()) + " step(s) run, grabs in " + dir);
		return;
	}

	const ProbeStepSplit ps = SplitProbeStep(steps[index]);
	const QString &step = ps.text;
	const QString &verb = ps.verb;
	const QString &rest = ps.rest;
	const QString &arg = ps.arg;
	const QString &arg2 = ps.arg2;

	QWidget *root = UiProbeRoot();
	/* dialog: named a helper window this dialog owns; measure that until it closes or the script asks for
	 * the page back. A hidden window is dropped rather than measured: its geometry is the last one it had,
	 * and a dump of a closed window reads as a pass. */
	if (probeUiRoot_) {
		if (probeUiRoot_->isVisible())
			root = probeUiRoot_;
		else
			probeUiRoot_ = nullptr;
	}
	QWidget *page = ui->settingsPages ? ui->settingsPages->currentWidget() : nullptr;
	ProbeNote("step", QString::number(index + 1) + "/" + QString::number(steps.size()) + " '" + step + "'");

	int next = delayMs;
	if (verb == "delay") {
		next = qMax(50, rest.toInt());
	} else if (verb == "log") {
		ProbeNote("mark", rest);
	} else if (UiProbeMainWindowVerb(verb, arg, arg2, step, dir)) {
		/* The one dispatch this step gets. The three handlers below are called for every other verb and
		 * each ignores what it does not own - safe only while a verb has exactly one home. When dialog:
		 * was dispatched from UiProbeControl and UiProbeReport both, its second run found the next modal
		 * up (the Settings dialog, whose title is the app's own "Settings" and which does carry a line
		 * edit somewhere), typed into it and called accept(): the dialog closed, the chain died with its
		 * host, and t69 lost its last ten steps - its Apply, its geometry dump and its grabs - while the
		 * log carried two `dialog: typed` lines that one step owed nothing (measured 2026-12-11). */
	} else {
		UiProbeNavigate(verb, arg, arg2, step, root);
		UiProbeControl(verb, arg, arg2, step, root);
		UiProbeReport(verb, arg, arg2, step, dir, root, page);
		if (verb == "page" || verb == "tab")
			next = qMax(next, 600); // a page switch re-runs every load hook of that page
	}

	QTimer::singleShot(next, this, [this, steps, index, dir, next]() { RunUiProbe(steps, index + 1, dir, next); });
}

/* The MAIN-WINDOW arm's engine: the same script, the same split, chained on the main window's timers instead of
 * the Settings dialog's, and dispatched only to the verbs rooted at that window. Why it exists: the dialog's
 * constructor was the only thing that could pump a step chain, so a case that measures the Scenes dock, the
 * Scene Grid dock or the scene tree had to open a modal Settings page on the developer's desktop first - and no
 * case asserted on anything that page holds. A step that is not one of the family answers MISS rather than
 * doing nothing: a script written for the dialog arm must fail loudly here, not measure quietly nothing
 * (AGENTS 8 rule 2).
 *
 * What it gives up is deliberate: no page:, no tab:, no field:, no dialog:, and no probeUiRoot_ override - every
 * one of those names a widget of a dialog this arm does not have. */
static void RunMainWindowProbe(const QStringList &steps, int index, const QString &dir, int delayMs)
{
	if (index >= steps.size()) {
		ProbeNote("done", QString::number(steps.size()) + " step(s) run, grabs in " + dir +
					  " (main-window arm: no dialog was opened)");
		return;
	}

	const ProbeStepSplit ps = SplitProbeStep(steps[index]);
	ProbeNote("step", QString::number(index + 1) + "/" + QString::number(steps.size()) + " '" + ps.text + "'");

	int next = delayMs;
	if (ps.verb == QLatin1String("delay")) {
		next = qMax(50, ps.rest.toInt());
	} else if (ps.verb == QLatin1String("log")) {
		ProbeNote("mark", ps.rest);
	} else if (ps.verb == QLatin1String("close")) {
		/* Not a MISS: MISS means a step pointed at a widget that is not there, and this step points at
		 * nothing that is missing - a script carried over from the settings@ shape keeps its trailing
		 * close, and the honest answer is that there was no window to close. */
		ProbeNote("mark", "close: this arm opened no dialog, so there is nothing to close");
	} else if (!UiProbeMainWindowVerb(ps.verb, ps.arg, ps.arg2, ps.text, dir)) {
		ProbeMiss(ps.text, ps.verb + ": not a main-window verb - this arm runs no Settings dialog "
					     "(arm it with settings@ for the dialog's verbs)");
	}

	QWidget *win = ProbeMainWindow(ps.text);
	if (!win)
		return;
	QTimer::singleShot(next, win, [steps, index, dir, next]() { RunMainWindowProbe(steps, index + 1, dir, next); });
}

/* Arm the probe on the MAIN WINDOW: the same two environment variables and the same script, with no dialog
 * constructed at all. OBSBasic's mainprobe@ action calls this. The 1500 ms before the first step is the dialog
 * arm's own settle window, and it is needed here for the same reason - the docks, their models and the grid's
 * theme metrics are populated after the window's constructor returns, and a step that runs before they settle
 * measures an empty view and calls it a pass. */
void OBSBasicSettings::StartMainWindowProbe()
{
	const QString dir = QString::fromLocal8Bit(qgetenv("OBS_PREGATE_UIPROBE"));
	if (dir.isEmpty())
		return;

	QStringList steps =
		QString::fromLocal8Bit(qgetenv("OBS_PREGATE_UISTEPS")).split(QLatin1Char(','), Qt::SkipEmptyParts);
	if (steps.isEmpty()) {
		blog(LOG_WARNING, "pregate-ui: the main-window arm needs OBS_PREGATE_UISTEPS - nothing is armed");
		return;
	}

	if (!QDir().mkpath(dir)) {
		blog(LOG_WARNING, "pregate-ui: cannot create the output directory '%s' - the probe is disabled",
		     qUtf8Printable(dir));
		return;
	}

	QWidget *win = ProbeMainWindow(QStringLiteral("arm"));
	if (!win)
		return;

	ProbeNote("armed", QString::number(steps.size()) + " step(s) -> " + dir + " (main-window arm)");
	QTimer::singleShot(1500, win, [dir, steps]() { RunMainWindowProbe(steps, 0, dir, 300); });
}

/* The witness for a window that exists for a frame.
 *
 * Every verb of this probe runs **after** the dialog is constructed, so a window that appears and vanishes
 * *during* the constructor is invisible to all of them: the grab comes later, the geometry dump comes later,
 * and a desktop screenshot is not the harness's to take (AGENTS 9.10). The report of 2026-12-23 was exactly
 * that shape - "a small window that pops up for a split second ... title bar obs64 and is completely black" -
 * and it was a widget of the resolution-override row created parentless and shown by its own build pass:
 * `QWidget::setVisible(true)` on a child of a **parentless** widget shows that widget's window, so the row was
 * a top-level window of its own (496x60, no caption, no title, so Windows paints the executable's name) until
 * the caller placed it in a layout and reparented it. Nothing in this app could see it; an outside poller of
 * the pid's windows caught it in one 5 ms sample.
 *
 * So the probe carries the channel that can: an application-level event filter, armed by `settings@` **before**
 * the dialog is constructed, that logs one line per `QEvent::Show` of a top-level widget with the two fields
 * that identify a window - its objectName and its windowTitle. A window with neither is a widget that escaped
 * into being a window of its own, because every window this app really shows is named (the main window builds
 * its title in OBSBasic, the dialogs and docks carry a title, a tooltip or a menu is a Popup/ToolTip type, not a
 * Window type). That is the assertion `t105` makes.
 *
 * It is a witness, never an intervention: the filter logs and returns false, so the event still goes where it
 * was going, and it is installed only when the probe is armed - a user's session never carries it. */
namespace {
class PregateTopLevelWatcher : public QObject {
public:
	/* QObject's own parent-taking constructor is not inherited implicitly, so the filter states it: the object
	 * is parented to the application, which is what ties its life to the event loop it filters. And it installs
	 * itself, because `new` alone does not - a witness that is constructed but never installed arms, prints its
	 * own armed line, and then hears nothing at all (measured on the first run of this channel: the census still
	 * caught the window, the log had no SHOW line, and the two disagreed). */
	explicit PregateTopLevelWatcher(QObject *parent) : QObject(parent)
	{
		if (parent)
			parent->installEventFilter(this);
	}

	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() != QEvent::Show)
			return false;

		auto *w = qobject_cast<QWidget *>(watched);
		if (!w || !w->isWindow())
			return false;

		const QString cls = QString::fromLatin1(w->metaObject()->className());
		/* Qt's own plumbing rather than a window this app made: the tray helper and the platform
		 * observer windows exist in every Qt process, carry no object name and no title, and would
		 * otherwise read as the defect this line exists to catch. */
		if (cls == QLatin1String("QTrayIconMessageWindow") || cls.endsWith(QLatin1String("ObserverWindow")))
			return false;

		const QRect g = w->geometry();
		const QString qparent = w->parent() ? QString::fromLatin1(w->parent()->metaObject()->className())
						    : QStringLiteral("-");
		/* type= is Qt's own window type in hex, and it is the field that separates a window from a popup:
		 * a plain top-level widget is 0x1, a menu or a completion list is 0xb, a tooltip 0xd, a tool 0xe.
		 * A gate that asked only "nameless and titleless" would fail every menu the probe opens. */
		ProbeNote(
			"toplevel",
			QStringLiteral("SHOW class='%1' obj='%2' title='%3' size=%4x%5 pos=%6,%7 qparent='%8' type=0x9")
				.arg(cls, w->objectName(), w->windowTitle())
				.arg(g.width())
				.arg(g.height())
				.arg(g.x())
				.arg(g.y())
				.arg(qparent)
				.arg(static_cast<uint>(w->windowType()), 0, 16));
		return false;
	}
};
} // namespace

/* Called from SchedulePregateActions' settings@ verb, before the dialog is constructed - arming it inside
 * StartUiProbe() would be one constructor too late, which is exactly where the defect lives. Idempotent, so
 * both probe arms may ask for it. */
void OBSBasicSettings::ArmUiProbeTopLevelWatch()
{
	if (QString::fromLocal8Bit(qgetenv("OBS_PREGATE_UIPROBE")).isEmpty())
		return; /* unset variable = the probe is disabled, entirely: no filter, no line */

	static bool armed = false;
	if (armed)
		return;
	armed = true;

	/* Parented to the application, so the filter object dies with it and never outlives the event loop it
	 * sits in. */
	(void)new PregateTopLevelWatcher(qApp);
	ProbeNote("toplevel", "armed: every Show of a top-level widget is logged");
}

/* Arm the probe. Called from the constructor; the env vars are read once, and with OBS_PREGATE_UIPROBE unset
 * this function returns without touching a timer, a widget or a file - which is the state every user's
 * session runs in. */
void OBSBasicSettings::StartUiProbe()
{
	const QString dir = QString::fromLocal8Bit(qgetenv("OBS_PREGATE_UIPROBE"));
	if (dir.isEmpty())
		return;

	QStringList steps =
		QString::fromLocal8Bit(qgetenv("OBS_PREGATE_UISTEPS")).split(QLatin1Char(','), Qt::SkipEmptyParts);
	if (steps.isEmpty())
		steps = {QStringLiteral("page:output"), QStringLiteral("geom"), QStringLiteral("grab:tab")};

	if (!QDir().mkpath(dir)) {
		blog(LOG_WARNING, "pregate-ui: cannot create the output directory '%s' - the probe is disabled",
		     qUtf8Printable(dir));
		return;
	}

	ProbeNote("armed", QString::number(steps.size()) + " step(s) -> " + dir);
	/* The pages are populated after the constructor returns - the encoder and service lists, the
	 * properties views - and a modal exec() loop does not settle layout the way a main window does, so
	 * the first step waits 1500 ms before it measures anything. */
	QTimer::singleShot(1500, this, [this, dir, steps]() { RunUiProbe(steps, 0, dir, 300); });
}
/* OBS_PREGATE_UIPROBE-END */
