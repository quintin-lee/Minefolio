/**
 * @file 纯 TypeScript NIST SP 800-38D AES-256-GCM 降级加解密实现
 * @description 仅当非安全上下文（如 http:// 局域网 IP）导致浏览器禁用 crypto.subtle 时按需懒加载，
 *              保证 HTTPS 安全上下文下的首屏打包零体积增量。
 */

// prettier-ignore
const SBOX = new Uint8Array([
  0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
  0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
  0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
  0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
  0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
  0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
  0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
  0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
  0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
  0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
  0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
  0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
  0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
  0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
  0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
  0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
])

const RCON = new Uint8Array([0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40])

function subWord(w: number): number {
  return (
    ((SBOX[(w >>> 24) & 0xff]! << 24) |
      (SBOX[(w >>> 16) & 0xff]! << 16) |
      (SBOX[(w >>> 8) & 0xff]! << 8) |
      SBOX[w & 0xff]!) >>>
    0
  )
}

function rotWord(w: number): number {
  return ((w << 8) | (w >>> 24)) >>> 0
}

function expandAes256Key(key: Uint8Array): Uint32Array {
  const w = new Uint32Array(60)
  for (let i = 0; i < 8; i++) {
    w[i] =
      ((key[i * 4]! << 24) | (key[i * 4 + 1]! << 16) | (key[i * 4 + 2]! << 8) | key[i * 4 + 3]!) >>>
      0
  }
  for (let i = 8; i < 60; i++) {
    let temp = w[i - 1]!
    if (i % 8 === 0) {
      temp = (subWord(rotWord(temp)) ^ (RCON[i / 8]! << 24)) >>> 0
    } else if (i % 8 === 4) {
      temp = subWord(temp)
    }
    w[i] = (w[i - 8]! ^ temp) >>> 0
  }
  return w
}

function xtime(b: number): number {
  return ((b << 1) ^ (b & 0x80 ? 0x1b : 0)) & 0xff
}

function aes256EncryptBlock(rk: Uint32Array, input: Uint8Array, out: Uint8Array): void {
  const s = new Uint8Array(16)
  s.set(input)

  const addRoundKey = (round: number) => {
    const base = round * 4
    for (let c = 0; c < 4; c++) {
      const k = rk[base + c]!
      const off = c * 4
      s[off] = s[off]! ^ ((k >>> 24) & 0xff)
      s[off + 1] = s[off + 1]! ^ ((k >>> 16) & 0xff)
      s[off + 2] = s[off + 2]! ^ ((k >>> 8) & 0xff)
      s[off + 3] = s[off + 3]! ^ (k & 0xff)
    }
  }

  addRoundKey(0)
  for (let round = 1; round <= 14; round++) {
    // SubBytes
    for (let i = 0; i < 16; i++) {
      s[i] = SBOX[s[i]!]!
    }
    // ShiftRows
    let t = s[1]!
    s[1] = s[5]!
    s[5] = s[9]!
    s[9] = s[13]!
    s[13] = t

    t = s[2]!
    const t2 = s[6]!
    s[2] = s[10]!
    s[6] = s[14]!
    s[10] = t
    s[14] = t2

    t = s[15]!
    s[15] = s[11]!
    s[11] = s[7]!
    s[7] = s[3]!
    s[3] = t

    if (round < 14) {
      for (let c = 0; c < 4; c++) {
        const off = c * 4
        const a0 = s[off]!
        const a1 = s[off + 1]!
        const a2 = s[off + 2]!
        const a3 = s[off + 3]!
        const xorAll = a0 ^ a1 ^ a2 ^ a3
        s[off] = a0 ^ xorAll ^ xtime(a0 ^ a1)
        s[off + 1] = a1 ^ xorAll ^ xtime(a1 ^ a2)
        s[off + 2] = a2 ^ xorAll ^ xtime(a2 ^ a3)
        s[off + 3] = a3 ^ xorAll ^ xtime(a3 ^ a0)
      }
    }
    addRoundKey(round)
  }
  out.set(s)
}

function gfMul128(x: Uint8Array, y: Uint8Array): Uint8Array {
  const z = new Uint8Array(16)
  const v = new Uint8Array(y)
  for (let i = 0; i < 128; i++) {
    const bit = (x[i >>> 3]! >>> (7 - (i & 7))) & 1
    if (bit === 1) {
      for (let j = 0; j < 16; j++) {
        z[j] = z[j]! ^ v[j]!
      }
    }
    const lsb = v[15]! & 1
    for (let j = 15; j > 0; j--) {
      v[j] = ((v[j]! >>> 1) | ((v[j - 1]! & 1) << 7)) & 0xff
    }
    v[0] = (v[0]! >>> 1) & 0xff
    if (lsb === 1) {
      v[0] = v[0]! ^ 0xe1
    }
  }
  return z
}

function ghash(h: Uint8Array, aad: Uint8Array, ct: Uint8Array): Uint8Array {
  let x = new Uint8Array(16)
  const block = new Uint8Array(16)

  const feed = (data: Uint8Array) => {
    for (let off = 0; off < data.length; off += 16) {
      block.fill(0)
      const slice = data.subarray(off, Math.min(off + 16, data.length))
      block.set(slice)
      for (let i = 0; i < 16; i++) {
        x[i] = x[i]! ^ block[i]!
      }
      x = new Uint8Array(gfMul128(x, h))
    }
  }

  feed(aad)
  feed(ct)

  block.fill(0)
  const view = new DataView(block.buffer)
  const aadBitsHi = Math.floor((aad.length * 8) / 0x100000000)
  const aadBitsLo = (aad.length * 8) >>> 0
  const ctBitsHi = Math.floor((ct.length * 8) / 0x100000000)
  const ctBitsLo = (ct.length * 8) >>> 0
  view.setUint32(0, aadBitsHi, false)
  view.setUint32(4, aadBitsLo, false)
  view.setUint32(8, ctBitsHi, false)
  view.setUint32(12, ctBitsLo, false)

  for (let i = 0; i < 16; i++) {
    x[i] = x[i]! ^ block[i]!
  }
  return gfMul128(x, h)
}

function inc32(counter: Uint8Array): void {
  for (let i = 15; i >= 12; i--) {
    const v = (counter[i]! + 1) & 0xff
    counter[i] = v
    if (v !== 0) break
  }
}

function gctr(rk: Uint32Array, icb: Uint8Array, input: Uint8Array): Uint8Array {
  const out = new Uint8Array(input.length)
  if (input.length === 0) return out

  const cb = new Uint8Array(icb)
  const keystream = new Uint8Array(16)
  for (let off = 0; off < input.length; off += 16) {
    aes256EncryptBlock(rk, cb, keystream)
    const take = Math.min(16, input.length - off)
    for (let i = 0; i < take; i++) {
      out[off + i] = input[off + i]! ^ keystream[i]!
    }
    inc32(cb)
  }
  return out
}

function assertParams(key: Uint8Array, iv: Uint8Array): void {
  if (key.length !== 32) {
    throw new Error('AES-256-GCM key must be 32 bytes')
  }
  if (iv.length !== 12) {
    throw new Error('AES-256-GCM IV must be 12 bytes')
  }
}

/**
 * 纯 TypeScript AES-256-GCM 认证加密（返回 ciphertext || 16B tag）
 */
export function aesGcmEncryptPure(
  key: Uint8Array,
  iv: Uint8Array,
  plaintext: Uint8Array,
  aad: Uint8Array = new Uint8Array(0),
): Uint8Array {
  assertParams(key, iv)
  const rk = expandAes256Key(key)
  const h = new Uint8Array(16)
  aes256EncryptBlock(rk, new Uint8Array(16), h)

  const j0 = new Uint8Array(16)
  j0.set(iv, 0)
  j0[15] = 0x01

  const icb = new Uint8Array(j0)
  inc32(icb)
  const ct = gctr(rk, icb, plaintext)

  const s = ghash(h, aad, ct)
  const tagMask = new Uint8Array(16)
  aes256EncryptBlock(rk, j0, tagMask)

  const out = new Uint8Array(ct.length + 16)
  out.set(ct, 0)
  for (let i = 0; i < 16; i++) {
    out[ct.length + i] = s[i]! ^ tagMask[i]!
  }
  return out
}

/**
 * 纯 TypeScript AES-256-GCM 认证解密（输入为 ciphertext || 16B tag）
 */
export function aesGcmDecryptPure(
  key: Uint8Array,
  iv: Uint8Array,
  ctAndTag: Uint8Array,
  aad: Uint8Array = new Uint8Array(0),
): Uint8Array {
  assertParams(key, iv)
  if (ctAndTag.length < 16) {
    throw new Error('AES-GCM ciphertext too short')
  }
  const ctLen = ctAndTag.length - 16
  const ct = ctAndTag.subarray(0, ctLen)
  const givenTag = ctAndTag.subarray(ctLen)

  const rk = expandAes256Key(key)
  const h = new Uint8Array(16)
  aes256EncryptBlock(rk, new Uint8Array(16), h)

  const j0 = new Uint8Array(16)
  j0.set(iv, 0)
  j0[15] = 0x01

  const s = ghash(h, aad, ct)
  const tagMask = new Uint8Array(16)
  aes256EncryptBlock(rk, j0, tagMask)

  let diff = 0
  for (let i = 0; i < 16; i++) {
    diff |= givenTag[i]! ^ (s[i]! ^ tagMask[i]!)
  }
  if (diff !== 0) {
    throw new Error('AES-GCM authentication failed')
  }

  const icb = new Uint8Array(j0)
  inc32(icb)
  return gctr(rk, icb, ct)
}
