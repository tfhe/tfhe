#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "tfhe.h"
#include "lwesamples.h"

using Clock = std::chrono::steady_clock;

int main(int argc, char **argv) {
    const int nb = argc > 1 ? atoi(argv[1]) : 8;
    const Torus32 mu = modSwitchToTorus32(1, 8);
    TFheGateBootstrappingParameterSet *params = new_default_gate_bootstrapping_parameters(100);
    TFheGateBootstrappingSecretKeySet *keys = new_random_gate_bootstrapping_secret_keyset(params);
    const LweParams *ip = params->in_out_params;

    LweSample *in = new_LweSample_array(nb, ip);
    LweSample *seq = new_LweSample_array(nb, ip);
    LweSample *bat = new_LweSample_array(nb, ip);
    for (int i = 0; i < nb; ++i)
        lweSymEncrypt(in + i, modSwitchToTorus32(i, nb), 0.01, keys->lwe_key);

    auto t0 = Clock::now();
    for (int i = 0; i < nb; ++i) tfhe_bootstrap_FFT(seq + i, keys->cloud.bkFFT, mu, in + i);
    auto t1 = Clock::now();

    std::vector<const LweSample *> inptr(nb);
    std::vector<LweSample *> batptr(nb);
    for (int i = 0; i < nb; ++i) { inptr[i] = in + i; batptr[i] = bat + i; }
    tfhe_bootstrap_FFT_batch(batptr.data(), keys->cloud.bkFFT, mu, inptr.data(), nb, 1);
    auto t2 = Clock::now();

    // Batch must be bit-for-bit identical to sequential calls.
    int diff = 0;
    for (int i = 0; i < nb; ++i) {
        if (seq[i].b != bat[i].b) diff++;
        for (int j = 0; j < ip->n; ++j) if (seq[i].a[j] != bat[i].a[j]) diff++;
    }
    printf("batch vs sequential coefficient differences: %d\n", diff);

    // Multithreaded path.
    auto t3 = Clock::now();
    tfhe_bootstrap_FFT_batch(batptr.data(), keys->cloud.bkFFT, mu, inptr.data(), nb, 4);
    auto t4 = Clock::now();
    int diffmt = 0;
    for (int i = 0; i < nb; ++i) {
        if (seq[i].b != bat[i].b) diffmt++;
        for (int j = 0; j < ip->n; ++j) if (seq[i].a[j] != bat[i].a[j]) diffmt++;
    }
    printf("4-thread batch vs sequential differences: %d\n", diffmt);

    int bad = 0;
    for (int i = 0; i < nb; ++i) {
        bool got = t32tod(lwePhase(bat + i, keys->lwe_key)) > 0;
        bool want = t32tod(lwePhase(in + i, keys->lwe_key)) > 0;
        if (got != want) bad++;
    }
    printf("decryption errors: %d/%d\n", bad, nb);

    double seq_us = std::chrono::duration<double, std::micro>(t1 - t0).count() / nb;
    double bat_us = std::chrono::duration<double, std::micro>(t2 - t1).count() / nb;
    double mt_us = std::chrono::duration<double, std::micro>(t4 - t3).count() / nb;
    printf("sequential: %.1f us/call, batch(1 thread): %.1f us/call (%.2fx), batch(4 threads): %.1f us/call (%.2fx)\n",
           seq_us, bat_us, seq_us / bat_us, mt_us, seq_us / mt_us);

    delete_LweSample_array(nb, bat);
    delete_LweSample_array(nb, seq);
    delete_LweSample_array(nb, in);
    delete_gate_bootstrapping_secret_keyset(keys);
    delete_gate_bootstrapping_parameters(params);
    return (diff || diffmt || bad) ? 1 : 0;
}
