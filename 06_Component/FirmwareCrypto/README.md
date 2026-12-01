# Firmware cryptography dependencies

- Monocypher 4.0.2: unmodified `src/monocypher.*`, `src/optional/monocypher-ed25519.*`,
  and upstream license from https://github.com/LoupVaillant/Monocypher/tree/4.0.2.
  The firmware uses the standard Ed25519 verifier from the optional module.
- TinyCrypt v0.2.8: unmodified SHA-256 and utility source, their headers, and
  the upstream license from https://github.com/intel/tinycrypt/tree/v0.2.8.
  The firmware uses only streaming SHA-256 from this subset.
