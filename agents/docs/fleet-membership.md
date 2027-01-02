# Fleet Membership Policy

**Status:** decided by the project owner, January 2027. Do not change a rule
without the owner's agreement.

A fleet is a group of controllers that hold the same fleet key. This policy
covers everything in `fl::net` that lets a controller, phone or computer act
directly on another controller: Wi-Fi setup, credential sharing, messages and
firmware updates.

## Rules

1. **The fleet key is the only test of membership.** It is 256 bits and comes
   from pairing, or from a long random token the owner sets. A controller that
   proves it holds the key is a member. Nothing else makes one, and no mode
   skips the check.
2. **Members are equal and have full rights.** Any member may change another
   member's Wi-Fi, share credentials with it, send it messages, restart it and
   update its firmware. Do not add roles, an admin controller or a second
   password between members.
3. **Every other fleet secret is derived from the fleet key.** Use HKDF-SHA256
   with a separate label for each purpose. Never use the key itself as a
   password. Never derive a secret from something public, such as a device
   name, network name or MAC address.
4. **The setup network's password is one of these derived secrets.** It is the
   same on every controller in a fleet, so members can work it out and a person
   needs to learn it only once. It lets a person change the Wi-Fi settings of
   the controllers whose setup networks they can join, and nothing else. It does
   not make them a member and must not reveal the fleet key.
5. **A controller in a fleet has no unprotected way in.** If a secret cannot be
   derived or a check cannot run, refuse the action. Never fall back to an open
   network, plain text or a skipped check. The setup page answers only on the
   setup network, never on the normal Wi-Fi.
6. **Every action between members carries its own proof.** Full rights do not
   mean trusting whatever arrives. Check that a member sent the message, that it
   is meant for this controller and that it is not a replay. The setup page is
   the one exception: there, joining the setup network with its password is the
   proof. It must still refuse a change that another website made the browser
   send.
7. **Traffic between members is encrypted.** This includes credentials, messages
   and firmware, because sketches can contain passwords. Nothing turns it off.
   The one exception is discovery: the announcements controllers use to find
   each other, such as LAN beacons and network names. They carry no secrets.
   One that is not proven to come from a member may only make a controller look
   around, for example by scanning. It must never change a setting.

## Controllers without a fleet

A controller with no fleet key has no shared secret to check against, so it may
open its setup network without a password. That gives nobody any rights in a
fleet. Such a controller cannot share credentials, open sessions or take part in
updates between members.

## Firmware updates between members

Membership is the only permission needed. The receiver must still:

- check the whole image against an authenticated hash before it can boot;
- refuse an image built for a different chip or board;
- keep the old firmware until the new one has started and proved it works, and
  go back to it otherwise;
- allow one update at a time, through the same lock as every other update path.

These checks catch mistakes and damaged transfers. They do not limit what a
member may install.

This section is about updates sent over the network from one controller to
another. Developers still flash boards only through `fbuild deploy`, as
[AGENTS.md](../../AGENTS.md) requires.

## Accepted limits

These follow from the rules above. State them in user documentation, and never
describe the design as stronger than this.

- **One stolen controller exposes the whole fleet.** Its key gives full control
  of every member, including installing firmware.
- **One member cannot be removed on its own.** Every remaining controller needs
  a new key instead.
- **The key proves membership, not identity.** A member can claim another
  member's name.
- **There is no forward secrecy.** Someone who records traffic and later gets
  the key can decrypt it.
- **The setup password is shared.** Someone who was given it once can use any
  setup network in the fleet until the key changes. They can also read what a
  phone sends there if they record it joining, because the network uses WPA2.
- **The setup password is short.** It has 8 characters (40 bits), so that people
  can type it on a phone. Someone who records a phone joining can try every
  password on their own computer, which takes days on one fast graphics card.
  With it they can use any setup network in the fleet, as above. They do not get
  the fleet key and do not become a member.

## Where the code stands

This policy is the target. The code does not meet all of it yet.

| Part | State |
|---|---|
| Key check, encrypted credential sharing and messages | In review, [#5892](https://github.com/FastLED/FastLED/pull/5892). Not yet run on a board |
| Setup password from the fleet key | In review, #5892. If key storage cannot be read, the loaded key stays in use. With none loaded, no setup network opens until a read works. For a moment when the setup network starts, the radio can still use its previous, possibly open, settings. The page is not open then |
| Setup page only on the setup network | In review, #5892. Not yet run on a board |
| Setup page refuses requests from other websites | In review, #5892 |
| Discovery beacons and SSID bulletins | In review, #5892. Beacons are plain text and unsigned. Bulletins are signed but not encrypted. One can be replayed to a receiver that has restarted, so rule 6 is not fully met. An unsigned request for credentials (SOS) can only start a scan |
| Updates between members | Not started |
| Replacing the fleet key on every member | Not designed. Each controller has to be given the new key |
| `fl::net::OTA` web and Arduino IDE updates | On `master`, with their own password, sent without encryption. Must follow this policy on a controller that has a fleet key. It does not yet |
| `fl::net::BleWifi` Wi-Fi setup over Bluetooth | On `master`, open by default (no PIN, pairing or bonding). Must follow this policy on a controller that has a fleet key. It does not yet |
| `fl::net::Link` updates | On `master`, through the FastLED Link service, not between members |

Update this table in the same PR that changes the code.

## Checklist for a change to `fl::net`

- Can someone without the key reach this? If so, what can they change?
- Does it derive a new secret? Which label does it use?
- What happens when the key is missing, or changes while this is running?
- Is there a test that tries it without the key, with a wrong key and with a
  replay?
