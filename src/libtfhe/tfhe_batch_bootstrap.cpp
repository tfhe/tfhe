/*
 * Batched FFT bootstrapping.
 *
 * The blind rotation is the hot loop of TFHE.  Every iteration reads one
 * TGswSampleFFT from the bootstrapping key (about 100 KiB for the default
 * parameters) and does 2*d IFFTs plus 4*d+2 polynomial multiplications.
 * Processing several ciphertexts in lockstep keeps that key resident in cache
 * and reuses it for all ciphertexts of the batch.  Transform-domain reuse
 * (hoisting) is the only algorithmic change: each ciphertext still performs
 * exactly the same rotations, in the same order, with the same arithmetic.
 */

#include <cstdint>
#include "tfhe_core.h"
#include "tfhe.h"

#ifdef _OPENMP
#include <omp.h>
#define OMP_PARALLEL _Pragma("omp parallel num_threads(nthreads)")
#define OMP_FOR _Pragma("omp for schedule(static)")
#else
#define OMP_PARALLEL
#define OMP_FOR
#endif

#ifndef TFHE_TEST_ENVIRONMENT
/* ------------------------------------------------------------------------ */
/* batched blind rotation                                                    */
/* ------------------------------------------------------------------------ */

EXPORT void tfhe_blindRotate_FFT_batch(TLweSample **accum,
                                       const TGswSampleFFT *bk,
                                       const int32_t **bara,
                                       int32_t nb,
                                       int32_t n,
                                       const TGswParams *bk_params,
                                       int32_t nthreads) {
    if (nb <= 0) return;
    if (nthreads <= 0) nthreads = 1;
    const TLweParams *ap = bk_params->tlwe_params;

    OMP_PARALLEL {
        TLweSample *tmp = new_TLweSample(ap);
        for (int32_t i = 0; i < n; ++i) {
            const TGswSampleFFT *bki = bk + i;
            OMP_FOR
            for (int32_t b = 0; b < nb; ++b) {
                const int32_t ai = bara[b][i];
                if (ai == 0) continue; // same shortcut as tfhe_blindRotate_FFT
                TLweSample *cur = accum[b];
                tLweMulByXaiMinusOne(tmp, ai, cur, ap);
                tGswFFTExternMulToTLwe(tmp, bki, bk_params);
                tLweAddTo(tmp, cur, ap);
                // Exchange scratch and current: no per-rotation copy, as in
                // the single-ciphertext implementation.
                TLweSample *old = cur;
                accum[b] = tmp;
                tmp = old;
            }
        }
        delete_TLweSample(tmp);
    }
}

/* ------------------------------------------------------------------------ */
/* batched blind rotation and extraction                                     */
/* ------------------------------------------------------------------------ */

EXPORT void tfhe_blindRotateAndExtract_FFT_batch(LweSample **result,
                                                 const TorusPolynomial **v,
                                                 const TGswSampleFFT *bk,
                                                 const int32_t *barb,
                                                 const int32_t **bara,
                                                 int32_t nb,
                                                 int32_t n,
                                                 const TGswParams *bk_params,
                                                 int32_t nthreads) {
    if (nb <= 0) return;
    if (nthreads <= 0) nthreads = 1;
    const TLweParams *accum_params = bk_params->tlwe_params;
    const LweParams *extract_params = &accum_params->extracted_lweparams;
    const int32_t N = accum_params->N;
    const int32_t _2N = 2 * N;

    TLweSample **acc = new TLweSample *[nb];
    TorusPolynomial **tv = new TorusPolynomial *[nb];
    for (int32_t b = 0; b < nb; ++b) {
        tv[b] = new_TorusPolynomial(N);
        if (barb[b] != 0) torusPolynomialMulByXai(tv[b], _2N - barb[b], v[b]);
        else torusPolynomialCopy(tv[b], v[b]);
        acc[b] = new_TLweSample(accum_params);
        tLweNoiselessTrivial(acc[b], tv[b], accum_params);
    }

    tfhe_blindRotate_FFT_batch(acc, bk, bara, nb, n, bk_params, nthreads);

    OMP_PARALLEL {
        LweSample *u = new_LweSample(extract_params);
        OMP_FOR
        for (int32_t b = 0; b < nb; ++b) {
            tLweExtractLweSample(u, acc[b], extract_params, accum_params);
            // result is a fresh LWE sample; copy u into it.
            for (int32_t j = 0; j < extract_params->n; ++j) result[b]->a[j] = u->a[j];
            result[b]->b = u->b;
            result[b]->current_variance = u->current_variance;
        }
        delete_LweSample(u);
    }

    for (int32_t b = 0; b < nb; ++b) {
        delete_TLweSample(acc[b]);
        delete_TorusPolynomial(tv[b]);
    }
    delete[] acc;
    delete[] tv;
}

/* ------------------------------------------------------------------------ */
/* batched gate bootstrapping                                                 */
/* ------------------------------------------------------------------------ */

EXPORT void tfhe_bootstrap_FFT_batch(LweSample **result,
                                     const LweBootstrappingKeyFFT *bk,
                                     Torus32 mu,
                                     const LweSample **x,
                                     int32_t nb,
                                     int32_t nthreads) {
    if (nb <= 0) return;
    if (nthreads <= 0) nthreads = 1;
    const TGswParams *bk_params = bk->bk_params;
    const TLweParams *accum_params = bk->accum_params;
    const LweParams *in_params = bk->in_out_params;
    const int32_t N = accum_params->N;
    const int32_t Nx2 = 2 * N;
    const int32_t n = in_params->n;

    LweSample **u = new LweSample *[nb];
    for (int32_t b = 0; b < nb; ++b) u[b] = new_LweSample(&accum_params->extracted_lweparams);
    TorusPolynomial **testvect = new TorusPolynomial *[nb];
    int32_t **bara = new int32_t *[nb];
    int32_t *barb = new int32_t[nb];
    for (int32_t b = 0; b < nb; ++b) {
        testvect[b] = new_TorusPolynomial(N);
        for (int32_t j = 0; j < N; ++j) testvect[b]->coefsT[j] = mu;
        bara[b] = new int32_t[n];
        barb[b] = modSwitchFromTorus32(x[b]->b, Nx2);
        for (int32_t i = 0; i < n; ++i) bara[b][i] = modSwitchFromTorus32(x[b]->a[i], Nx2);
    }

    tfhe_blindRotateAndExtract_FFT_batch(u, (const TorusPolynomial **) testvect,
                                         bk->bkFFT, barb, (const int32_t **) bara,
                                         nb, n, bk_params, nthreads);

    OMP_PARALLEL {
        OMP_FOR
        for (int32_t b = 0; b < nb; ++b) lweKeySwitch(result[b], bk->ks, u[b]);
    }

    for (int32_t b = 0; b < nb; ++b) {
        delete_LweSample(u[b]);
        delete[] bara[b];
        delete_TorusPolynomial(testvect[b]);
    }
    delete[] u;
    delete[] barb;
    delete[] bara;
    delete[] testvect;
}

#endif // TFHE_TEST_ENVIRONMENT
