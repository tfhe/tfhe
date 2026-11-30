#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "tfhe.h"
#include "lwesamples.h"

using Clock = std::chrono::steady_clock;
static double us(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::micro>(b - a).count();
}

static bool decrypts(const LweSample *out, const LweSample *in, const LweKey *key) {
    return (t32tod(lwePhase(out, key)) > 0) == (t32tod(lwePhase(in, key)) > 0);
}

static void run(int ell, int nb) {
    const Torus32 mu = modSwitchToTorus32(1, 8);
    TFheGateBootstrappingParameterSet *params =
            new_block_binary_gate_bootstrapping_parameters(100, ell);
    TFheGateBootstrappingSecretKeySet *keys =
            new_random_block_binary_gate_bootstrapping_secret_keyset(params, ell);
    const LweParams *ip = params->in_out_params;
    LweSample *in = new_LweSample_array(nb, ip);
    LweSample *out = new_LweSample_array(nb, ip);
    for (int i = 0; i < nb; ++i)
        lweSymEncrypt(in + i, modSwitchToTorus32(i, nb), 0.01, keys->lwe_key);

    auto t0 = Clock::now();
    for (int i = 0; i < nb; ++i) tfhe_bootstrap_FFT_block(out + i, keys->cloud.bkFFT, mu, in + i, ell);
    auto t1 = Clock::now();
    int bad = 0;
    for (int i = 0; i < nb; ++i) if (!decrypts(out + i, in + i, keys->lwe_key)) bad++;

    std::vector<const LweSample*> inp(nb); std::vector<LweSample*> outp(nb);
    for (int i = 0; i < nb; ++i) { inp[i] = in + i; outp[i] = out + i; }
    auto t2 = Clock::now();
    tfhe_bootstrap_FFT_block_batch(outp.data(), keys->cloud.bkFFT, mu, inp.data(), nb, ell, 1);
    auto t3 = Clock::now();
    auto t4 = Clock::now();
    tfhe_bootstrap_FFT_block_batch(outp.data(), keys->cloud.bkFFT, mu, inp.data(), nb, ell, 4);
    auto t5 = Clock::now();
    printf("block ell=%d n=%d errors=%d/%d seq=%.1fus batch1=%.1fus batch4=%.1fus\n",
           ell, ip->n, bad, nb, us(t0,t1)/nb, us(t2,t3)/nb, us(t4,t5)/nb);
    delete_LweSample_array(nb, out); delete_LweSample_array(nb, in);
    delete_gate_bootstrapping_secret_keyset(keys);
    delete_gate_bootstrapping_parameters(params);
}

static void run_fast(int ell, int nb) {
    const Torus32 mu = modSwitchToTorus32(1, 8);
    BlockBinaryKeys *keys = new_block_binary_keys(100, ell);
    const LweParams *ip = keys->params->in_out_params;
    LweSample *in = new_LweSample_array(nb, ip);
    LweSample *out = new_LweSample_array(nb, ip);
    LweSample *seq = new_LweSample_array(nb, ip);
    for (int i = 0; i < nb; ++i)
        lweSymEncrypt(in + i, modSwitchToTorus32(i, nb), 0.01, keys->lwe_key);

    auto t0 = Clock::now();
    for (int i = 0; i < nb; ++i) tfhe_bootstrap_fast(out + i, keys, mu, in + i, ell);
    auto t1 = Clock::now();
    for (int i = 0; i < nb; ++i) {
        seq[i].b = out[i].b;
        seq[i].current_variance = out[i].current_variance;
        for (int j = 0; j < ip->n; ++j) seq[i].a[j] = out[i].a[j];
    }
    int bad = 0;
    for (int i = 0; i < nb; ++i) if (!decrypts(out + i, in + i, keys->lwe_key)) bad++;

    std::vector<const LweSample*> inp(nb); std::vector<LweSample*> outp(nb);
    for (int i = 0; i < nb; ++i) { inp[i] = in + i; outp[i] = out + i; }
    auto t2 = Clock::now();
    tfhe_bootstrap_fast_batch(outp.data(), keys, mu, inp.data(), nb, ell, 1);
    auto t3 = Clock::now();
    int diff1 = 0;
    for (int i = 0; i < nb; ++i) {
        if (seq[i].b != out[i].b) diff1++;
        for (int j = 0; j < ip->n; ++j) if (seq[i].a[j] != out[i].a[j]) diff1++;
    }
    auto t4 = Clock::now();
    tfhe_bootstrap_fast_batch(outp.data(), keys, mu, inp.data(), nb, ell, 4);
    auto t5 = Clock::now();
    int diff4 = 0;
    for (int i = 0; i < nb; ++i) {
        if (seq[i].b != out[i].b) diff4++;
        for (int j = 0; j < ip->n; ++j) if (seq[i].a[j] != out[i].a[j]) diff4++;
    }
    int bad2 = 0;
    for (int i = 0; i < nb; ++i) if (!decrypts(out + i, in + i, keys->lwe_key)) bad2++;

    printf("fast ell=%d n=%d errors=%d/%d,%d/%d bitdiffs=%d,%d seq=%.1fus batch1=%.1fus batch4=%.1fus\n",
           ell, ip->n, bad, nb, bad2, nb, diff1, diff4, us(t0,t1)/nb, us(t2,t3)/nb, us(t4,t5)/nb);
    delete_LweSample_array(nb, seq);
    delete_LweSample_array(nb, out); delete_LweSample_array(nb, in);
    delete_block_binary_keys(keys);
}

int main(int argc, char **argv) {
    int nb = argc > 1 ? atoi(argv[1]) : 32;
    TFheGateBootstrappingParameterSet *p = new_default_gate_bootstrapping_parameters(100);
    TFheGateBootstrappingSecretKeySet *keys = new_random_gate_bootstrapping_secret_keyset(p);
    const Torus32 mu = modSwitchToTorus32(1, 8);
    const LweParams *ip = p->in_out_params;
    LweSample *in = new_LweSample_array(nb, ip), *out = new_LweSample_array(nb, ip);
    for (int i = 0; i < nb; ++i) lweSymEncrypt(in + i, modSwitchToTorus32(i, nb), 0.01, keys->lwe_key);
    auto t0 = Clock::now();
    for (int i = 0; i < nb; ++i) tfhe_bootstrap_FFT(out + i, keys->cloud.bkFFT, mu, in + i);
    printf("classic n=%d seq=%.1fus\n", ip->n, us(t0, Clock::now())/nb);
    delete_LweSample_array(nb, out); delete_LweSample_array(nb, in);
    delete_gate_bootstrapping_secret_keyset(keys); delete_gate_bootstrapping_parameters(p);
    for (int ell : {2, 3, 4}) run(ell, nb);
    for (int ell : {2, 3, 4, 5, 6}) run_fast(ell, nb);
    return 0;
}
