/*
 * cryptotest.c - Test crypto primitives against known vectors.
 */

#include "ulib.h"
#include "crypto.h"

static int tests_run, tests_passed, tests_failed;

static void pass(const char *name)
{
    printf("  PASS: %s\n", name);
    tests_run++; tests_passed++;
}

static void fail(const char *name, const char *reason)
{
    printf("  FAIL: %s (%s)\n", name, reason);
    tests_run++; tests_failed++;
}

/* Parse hex string into bytes. Returns byte count. */
static int hexparse(const char *hex, uint8 *out, int maxlen)
{
    int n = 0;
    while (*hex && n < maxlen) {
        int hi = 0, lo = 0;
        char c = *hex++;
        if (c >= '0' && c <= '9') hi = c - '0';
        else if (c >= 'a' && c <= 'f') hi = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') hi = c - 'A' + 10;
        else continue;
        c = *hex++;
        if (c >= '0' && c <= '9') lo = c - '0';
        else if (c >= 'a' && c <= 'f') lo = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') lo = c - 'A' + 10;
        out[n++] = (hi << 4) | lo;
    }
    return n;
}

/* Compare hash output to expected hex string */
static int check_hash(const uint8 *got, const char *expected_hex, int len)
{
    uint8 expected[64];
    hexparse(expected_hex, expected, 64);
    return memcmp(got, expected, len) == 0;
}

static void test_sha256(void)
{
    uint8 hash[32];

    /* Empty string */
    sha256("", 0, hash);
    if (check_hash(hash, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", 32))
        pass("sha256 empty");
    else fail("sha256 empty", "mismatch");

    /* "abc" */
    sha256("abc", 3, hash);
    if (check_hash(hash, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 32))
        pass("sha256 abc");
    else fail("sha256 abc", "mismatch");

    /* 448-bit message */
    sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, hash);
    if (check_hash(hash, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", 32))
        pass("sha256 448bit");
    else fail("sha256 448bit", "mismatch");
}

static void test_hmac_sha256(void)
{
    uint8 key[20], mac[32];
    memset(key, 0x0b, 20);

    hmac_sha256(key, 20, "Hi There", 8, mac);
    if (check_hash(mac, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", 32))
        pass("hmac-sha256 rfc4231-1");
    else fail("hmac-sha256 rfc4231-1", "mismatch");
}

static void test_hkdf(void)
{
    uint8 ikm[22], salt[13], info[10], prk[32], okm[42];

    hexparse("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b", ikm, 22);
    hexparse("000102030405060708090a0b0c", salt, 13);
    hexparse("f0f1f2f3f4f5f6f7f8f9", info, 10);

    hkdf_extract(salt, 13, ikm, 22, prk);
    if (check_hash(prk, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5", 32))
        pass("hkdf-extract rfc5869-1");
    else fail("hkdf-extract rfc5869-1", "mismatch");

    hkdf_expand(prk, info, 10, okm, 42);
    uint8 expected_okm[42];
    hexparse("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865", expected_okm, 42);
    if (memcmp(okm, expected_okm, 42) == 0)
        pass("hkdf-expand rfc5869-1");
    else fail("hkdf-expand rfc5869-1", "mismatch");
}

static void test_aes128(void)
{
    uint8 key[16], pt[16], ct[16], out[16];

    hexparse("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
    hexparse("3243f6a8885a308d313198a2e0370734", pt, 16);
    hexparse("3925841d02dc09fbdc118597196a0b32", ct, 16);

    aes128_ctx ctx;
    aes128_init(&ctx, key);
    aes128_encrypt(&ctx, pt, out);

    if (memcmp(out, ct, 16) == 0)
        pass("aes128 fips197");
    else {
        printf("    got: ");
        for (int i = 0; i < 16; i++) printf("%x ", out[i]);
        printf("\n");
        fail("aes128 fips197", "mismatch");
    }
}

static void test_aes128_gcm(void)
{
    uint8 key[16], iv[12], pt[64], ct[64], tag[16];
    uint8 out_ct[64], out_tag[16], out_pt[64];

    hexparse("feffe9928665731c6d6a8f9467308308", key, 16);
    hexparse("cafebabefacedbaddecaf888", iv, 12);
    hexparse("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255", pt, 64);
    hexparse("42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985", ct, 64);
    hexparse("4d5c2af327cd64a62cf35abd2ba6fab4", tag, 16);

    aes128_gcm_encrypt(key, iv, 0, 0, pt, 64, out_ct, out_tag);

    if (memcmp(out_ct, ct, 64) == 0)
        pass("gcm encrypt ciphertext");
    else fail("gcm encrypt ciphertext", "mismatch");

    if (memcmp(out_tag, tag, 16) == 0)
        pass("gcm encrypt tag");
    else {
        printf("    tag got: ");
        for (int i = 0; i < 16; i++) printf("%x ", out_tag[i]);
        printf("\n");
        fail("gcm encrypt tag", "mismatch");
    }

    int r = aes128_gcm_decrypt(key, iv, 0, 0, ct, 64, out_pt, tag);
    if (r == 0 && memcmp(out_pt, pt, 64) == 0)
        pass("gcm decrypt");
    else fail("gcm decrypt", r ? "tag verify failed" : "plaintext mismatch");
}

static void test_x25519(void)
{
    uint8 alice_sk[32], alice_pk[32], bob_sk[32], bob_pk[32];
    uint8 shared1[32], shared2[32], expected[32];

    hexparse("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_sk, 32);
    hexparse("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", alice_pk, 32);
    hexparse("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bob_sk, 32);
    hexparse("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pk, 32);
    hexparse("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", expected, 32);

    /* Verify public key generation */
    uint8 computed_pk[32];
    x25519_base(computed_pk, alice_sk);
    if (memcmp(computed_pk, alice_pk, 32) == 0)
        pass("x25519 alice pubkey");
    else fail("x25519 alice pubkey", "mismatch");

    x25519_base(computed_pk, bob_sk);
    if (memcmp(computed_pk, bob_pk, 32) == 0)
        pass("x25519 bob pubkey");
    else fail("x25519 bob pubkey", "mismatch");

    /* Verify shared secret */
    x25519(shared1, alice_sk, bob_pk);
    x25519(shared2, bob_sk, alice_pk);

    if (memcmp(shared1, expected, 32) == 0)
        pass("x25519 shared secret (alice)");
    else fail("x25519 shared secret (alice)", "mismatch");

    if (memcmp(shared2, expected, 32) == 0)
        pass("x25519 shared secret (bob)");
    else fail("x25519 shared secret (bob)", "mismatch");
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    printf("=== crypto test suite ===\n");
    test_sha256();
    test_hmac_sha256();
    test_hkdf();
    test_aes128();

    test_aes128_gcm();
    test_x25519();

    printf("=== %d tests: %d passed, %d failed ===\n",
           tests_run, tests_passed, tests_failed);
    return tests_failed ? 1 : 0;
}
