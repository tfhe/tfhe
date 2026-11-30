/*
 * Block-binary TFHE bootstrapping.
 *
 * For each block of ell secret-key bits the accumulator is held fixed while
 * all ell CMUX contributions are computed.  The gadget decomposition of the
 * accumulator is converted to Fourier form once per block instead of once per
 * bit: ceil(n/ell) IFFT batches and FFT batches instead of n.
 *
 * ACC <- ACC + sum_i (X^a_i - 1) * (decomp(ACC) (*) BK_i)
 *
 * The identity (X^a-1)*(decomp(ACC) (*) BK) = decomp(ACC) (*) ((X^a-1)*BK)
 * makes this the same ring operation as the sequential CMUX loop; only the
 * noise cross terms between bits of the same block differ (factor < 2 in the
 * reference parameter analysis).
 */

#include <cstdint>
#include <random>
#include "tfhe_core.h"
#include "tfhe.h"
#include "tfhe_block_binary.h"
#include "tfhe_garbage_collector.h"
#include "numeric_functions.h"

#ifdef _OPENMP
#include <omp.h>
#define OMP_PARALLEL _Pragma("omp parallel num_threads(nthreads)")
#define OMP_FOR _Pragma("omp for schedule(static)")
#define OMP_PARALLEL_FOR _Pragma("omp parallel for schedule(static) num_threads(nthreads)")
#else
#define OMP_PARALLEL
#define OMP_FOR
#define OMP_PARALLEL_FOR
#endif

extern "C" void LagrangeHalfCPolynomialSetXaiMinusOne(LagrangeHalfCPolynomial *result,
                                                      const int32_t ai);

static int32_t block_binary_n(int32_t ell) {
    // Table "128-bit Security level", ASIACCS 2023 (Lee, Min, Seo, Song).
    switch (ell) {
        case 2: return 630;
        case 3: return 687;
        case 4: return 788;
        case 5: return 885;
        case 6: return 978;
        default: return 0;
    }
}

EXPORT TFheGateBootstrappingParameterSet *
new_block_binary_gate_bootstrapping_parameters(int32_t minimum_lambda, int32_t ell) {
    const int32_t n = block_binary_n(ell);
    if (minimum_lambda <= 80 || n == 0)
        die_dramatically("block-binary parameters: need minimum_lambda in (80,128] and ell in [2,6]");

    static const int32_t N = 1024;
    static const int32_t k = 1;
    static const int32_t bk_l = 3;
    static const int32_t bk_Bgbit = 7;
    static const int32_t ks_basebit = 2;
    static const int32_t ks_length = 8;
    static const double ks_stdev = pow(2., -15);
    static const double bk_stdev = pow(2., -25);
    static const double max_stdev = 0.012467;

    LweParams *params_in = new_LweParams(n, ks_stdev, max_stdev);
    TLweParams *params_accum = new_TLweParams(N, k, bk_stdev, max_stdev);
    TGswParams *params_bk = new_TGswParams(bk_l, bk_Bgbit, params_accum);

    TfheGarbageCollector::register_param(params_in);
    TfheGarbageCollector::register_param(params_accum);
    TfheGarbageCollector::register_param(params_bk);

    return new TFheGateBootstrappingParameterSet(ks_length, ks_basebit, params_in, params_bk);
}

EXPORT void blockBinaryLweKeyGen(LweKey *key, int32_t ell) {
    const int32_t n = key->params->n;
    std::uniform_int_distribution<int32_t> distribution(0, ell);
    for (int32_t start = 0; start < n; start += ell) {
        const int32_t len = (n - start < ell) ? n - start : ell;
        for (int32_t j = 0; j < len; ++j) key->key[start + j] = 0;
        const int32_t choice = distribution(generator); // 0 = empty block
        if (choice > 0) key->key[start + choice - 1] = 1;
    }
}

EXPORT TFheGateBootstrappingSecretKeySet *
new_random_block_binary_gate_bootstrapping_secret_keyset(
        const TFheGateBootstrappingParameterSet *params, int32_t ell) {
    LweKey *lwe_key = new_LweKey(params->in_out_params);
    blockBinaryLweKeyGen(lwe_key, ell);
    TGswKey *tgsw_key = new_TGswKey(params->tgsw_params);
    tGswKeyGen(tgsw_key);
    LweBootstrappingKey *bk = new_LweBootstrappingKey(params->ks_t, params->ks_basebit,
                                                      params->in_out_params, params->tgsw_params);
    tfhe_createLweBootstrappingKey(bk, lwe_key, tgsw_key);
    LweBootstrappingKeyFFT *bkFFT = new_LweBootstrappingKeyFFT(bk);
    return new TFheGateBootstrappingSecretKeySet(params, bk, bkFFT, lwe_key, tgsw_key);
}

EXPORT BlockBinaryKeys *new_block_binary_keys(int32_t minimum_lambda, int32_t ell) {
    TFheGateBootstrappingParameterSet *params =
            new_block_binary_gate_bootstrapping_parameters(minimum_lambda, ell);
    const int32_t n = params->in_out_params->n;
    const int32_t N = params->tgsw_params->tlwe_params->N;

    LweKey *lwe_key = new_LweKey(params->in_out_params);
    blockBinaryLweKeyGen(lwe_key, ell);
    TGswKey *tgsw_key = new_TGswKey(params->tgsw_params);
    tGswKeyGen(tgsw_key);

    // Compact key switching needs t_i = s_i for i < n.  Set this before the
    // bootstrapping key is generated, since BK_i encrypts s_i under t.
    for (int32_t i = 0; i < n; ++i) tgsw_key->tlwe_key.key[0].coefs[i] = lwe_key->key[i];

    LweBootstrappingKey *bk = new_LweBootstrappingKey(params->ks_t, params->ks_basebit,
                                                      params->in_out_params, params->tgsw_params);
    tfhe_createLweBootstrappingKey(bk, lwe_key, tgsw_key);
    LweBootstrappingKeyFFT *bkFFT = new_LweBootstrappingKeyFFT(bk);

    const int32_t m = N - n;
    LweParams *in_params_compact = new_LweParams(m, 0., 1.);
    LweKey *in_key_compact = new_LweKey(in_params_compact);
    for (int32_t i = 0; i < m; ++i) in_key_compact->key[i] = tgsw_key->tlwe_key.key[0].coefs[n + i];
    LweKeySwitchKey *ks_compact = new_LweKeySwitchKey(m, params->ks_t, params->ks_basebit,
                                                      params->in_out_params);
    lweCreateKeySwitchKey(ks_compact, in_key_compact, lwe_key);
    delete_LweKey(in_key_compact);
    delete_LweParams(in_params_compact);

    BlockBinaryKeys *keys = new BlockBinaryKeys;
    keys->params = params;
    keys->lwe_key = lwe_key;
    keys->tgsw_key = tgsw_key;
    keys->bk = bk;
    keys->bkFFT = bkFFT;
    keys->ks_compact = ks_compact;
    return keys;
}

EXPORT void delete_block_binary_keys(BlockBinaryKeys *keys) {
    delete_LweKeySwitchKey((LweKeySwitchKey *) keys->ks_compact);
    delete_LweBootstrappingKeyFFT((LweBootstrappingKeyFFT *) keys->bkFFT);
    delete_LweBootstrappingKey((LweBootstrappingKey *) keys->bk);
    delete_TGswKey((TGswKey *) keys->tgsw_key);
    delete_LweKey((LweKey *) keys->lwe_key);
    delete_gate_bootstrapping_parameters((TFheGateBootstrappingParameterSet *) keys->params);
    delete keys;
}

static void compactKeySwitch(LweSample *result, const LweKeySwitchKey *ks,
                             const LweSample *u, int32_t n_keep) {
    const int32_t m = ks->n;
    const int32_t t = ks->t;
    const int32_t basebit = ks->basebit;
    const uint32_t prec_offset = 1u << (32 - (1 + basebit * t));
    const uint32_t mask = (1u << basebit) - 1;
    const LweParams *params = ks->out_params;

    lweNoiselessTrivial(result, u->b, params);
    for (int32_t j = 0; j < params->n; ++j) result->a[j] = u->a[j];
    result->current_variance = u->current_variance;
    for (int32_t i = 0; i < m; ++i) {
        const uint32_t aibar = (uint32_t) u->a[n_keep + i] + prec_offset;
        for (int32_t j = 0; j < t; ++j) {
            const uint32_t aij = (aibar >> (32 - (j + 1) * basebit)) & mask;
            if (aij != 0) lweSubTo(result, &ks->ks[i][j][aij], params);
        }
    }
}

EXPORT void tfhe_blindRotate_FFT_block(TLweSample *accum, const TGswSampleFFT *bk,
                                       const int32_t *bara, int32_t n, int32_t ell,
                                       const TGswParams *bk_params) {
    const TLweParams *ap = bk_params->tlwe_params;
    const int32_t k = ap->k;
    const int32_t l = bk_params->l;
    const int32_t kpl = bk_params->kpl;
    const int32_t N = ap->N;

    IntPolynomial *deca = new_IntPolynomial_array(kpl, N);
    LagrangeHalfCPolynomial *decaFFT = new_LagrangeHalfCPolynomial_array(kpl, N);
    TLweSampleFFT *accFFT = new_TLweSampleFFT(ap);
    TLweSampleFFT *prodFFT = new_TLweSampleFFT(ap);
    TLweSampleFFT *rotFFT = new_TLweSampleFFT(ap);
    TLweSample *tmpCoeff = new_TLweSample(ap);
    LagrangeHalfCPolynomial *xaim1 = new_LagrangeHalfCPolynomial(N);

    for (int32_t start = 0; start < n; start += ell) {
        tLweFFTClear(accFFT, ap);

        // One decomposition of the (unchanged) accumulator per block.
        for (int32_t i = 0; i <= k; ++i)
            tGswTorus32PolynomialDecompH(deca + i * l, accum->a + i, bk_params);
        for (int32_t p = 0; p < kpl; ++p)
            IntPolynomial_ifft(decaFFT + p, deca + p);

        const int32_t len = (n - start < ell) ? n - start : ell;
        for (int32_t j = 0; j < len; ++j) {
            const int32_t i = start + j;
            const int32_t ai = bara[i];
            if (ai == 0) continue;

            tLweFFTClear(prodFFT, ap);
            for (int32_t p = 0; p < kpl; ++p)
                tLweFFTAddMulRTo(prodFFT, decaFFT + p, bk[i].all_samples + p, ap);

            LagrangeHalfCPolynomialSetXaiMinusOne(xaim1, ai);
            for (int32_t t = 0; t <= k; ++t) {
                LagrangeHalfCPolynomialMul(&rotFFT->a[t], &prodFFT->a[t], xaim1);
                LagrangeHalfCPolynomialAddTo(&accFFT->a[t], &rotFFT->a[t]);
            }
        }

        tLweFromFFTConvert(tmpCoeff, accFFT, ap);
        tLweAddTo(accum, tmpCoeff, ap);
    }

    delete_LagrangeHalfCPolynomial(xaim1);
    delete_TLweSample(tmpCoeff);
    delete_TLweSampleFFT(rotFFT);
    delete_TLweSampleFFT(prodFFT);
    delete_TLweSampleFFT(accFFT);
    delete_LagrangeHalfCPolynomial_array(kpl, decaFFT);
    delete_IntPolynomial_array(kpl, deca);
}

EXPORT void tfhe_bootstrap_FFT_block(LweSample *result, const LweBootstrappingKeyFFT *bk,
                                     Torus32 mu, const LweSample *x, int32_t ell) {
    const TGswParams *bk_params = bk->bk_params;
    const TLweParams *accum_params = bk->accum_params;
    const LweParams *in_params = bk->in_out_params;
    const int32_t N = accum_params->N;
    const int32_t Nx2 = 2 * N;
    const int32_t n = in_params->n;

    TorusPolynomial *testvect = new_TorusPolynomial(N);
    TorusPolynomial *testvectbis = new_TorusPolynomial(N);
    int32_t *bara = new int32_t[n];
    int32_t barb = modSwitchFromTorus32(x->b, Nx2);
    for (int32_t i = 0; i < n; ++i) bara[i] = modSwitchFromTorus32(x->a[i], Nx2);
    for (int32_t i = 0; i < N; ++i) testvect->coefsT[i] = mu;

    TLweSample *acc = new_TLweSample(accum_params);
    LweSample *u = new_LweSample(&accum_params->extracted_lweparams);
    if (barb != 0) torusPolynomialMulByXai(testvectbis, Nx2 - barb, testvect);
    else torusPolynomialCopy(testvectbis, testvect);
    tLweNoiselessTrivial(acc, testvectbis, accum_params);
    tfhe_blindRotate_FFT_block(acc, bk->bkFFT, bara, n, ell, bk_params);
    tLweExtractLweSample(u, acc, &accum_params->extracted_lweparams, accum_params);
    lweKeySwitch(result, bk->ks, u);

    delete_LweSample(u);
    delete_TLweSample(acc);
    delete[] bara;
    delete_TorusPolynomial(testvectbis);
    delete_TorusPolynomial(testvect);
}

EXPORT void tfhe_bootstrap_fast(LweSample *result, const BlockBinaryKeys *keys,
                                Torus32 mu, const LweSample *x, int32_t ell) {
    const TGswParams *bk_params = keys->params->tgsw_params;
    const TLweParams *accum_params = bk_params->tlwe_params;
    const int32_t N = accum_params->N;
    const int32_t Nx2 = 2 * N;
    const int32_t n = keys->params->in_out_params->n;

    TorusPolynomial *tv = new_TorusPolynomial(N);
    TorusPolynomial *tvrot = new_TorusPolynomial(N);
    for (int32_t i = 0; i < N; ++i) tv->coefsT[i] = mu;
    const int32_t barb = modSwitchFromTorus32(x->b, Nx2);
    if (barb != 0) torusPolynomialMulByXai(tvrot, Nx2 - barb, tv);
    else torusPolynomialCopy(tvrot, tv);

    int32_t *bara = new int32_t[n];
    for (int32_t i = 0; i < n; ++i) bara[i] = modSwitchFromTorus32(x->a[i], Nx2);
    TLweSample *acc = new_TLweSample(accum_params);
    LweSample *u = new_LweSample(&accum_params->extracted_lweparams);
    tLweNoiselessTrivial(acc, tvrot, accum_params);
    tfhe_blindRotate_FFT_block(acc, keys->bkFFT->bkFFT, bara, n, ell, bk_params);
    tLweExtractLweSample(u, acc, &accum_params->extracted_lweparams, accum_params);
    compactKeySwitch(result, keys->ks_compact, u, n);

    delete_LweSample(u);
    delete_TLweSample(acc);
    delete[] bara;
    delete_TorusPolynomial(tvrot);
    delete_TorusPolynomial(tv);
}

EXPORT void tfhe_bootstrap_fast_batch(LweSample **result, const BlockBinaryKeys *keys,
                                      Torus32 mu, const LweSample **x, int32_t nb,
                                      int32_t ell, int32_t nthreads) {
    if (nb <= 0) return;
    if (nthreads <= 0) nthreads = 1;
    const TGswParams *bk_params = keys->params->tgsw_params;
    const TLweParams *accum_params = bk_params->tlwe_params;
    const int32_t N = accum_params->N;
    const int32_t Nx2 = 2 * N;
    const int32_t n = keys->params->in_out_params->n;

    TLweSample **acc = new TLweSample *[nb];
    TorusPolynomial *tv = new_TorusPolynomial(N);
    TorusPolynomial *tvrot = new_TorusPolynomial(N);
    LweSample **u = new LweSample *[nb];
    int32_t **bara = new int32_t *[nb];
    for (int32_t i = 0; i < N; ++i) tv->coefsT[i] = mu;
    for (int32_t b = 0; b < nb; ++b) {
        const int32_t barb = modSwitchFromTorus32(x[b]->b, Nx2);
        if (barb != 0) torusPolynomialMulByXai(tvrot, Nx2 - barb, tv);
        else torusPolynomialCopy(tvrot, tv);
        acc[b] = new_TLweSample(accum_params);
        tLweNoiselessTrivial(acc[b], tvrot, accum_params);
        bara[b] = new int32_t[n];
        for (int32_t i = 0; i < n; ++i) bara[b][i] = modSwitchFromTorus32(x[b]->a[i], Nx2);
        u[b] = new_LweSample(&accum_params->extracted_lweparams);
    }

    tfhe_blindRotate_FFT_block_batch(acc, keys->bkFFT->bkFFT, (const int32_t **) bara,
                                     nb, n, ell, bk_params, nthreads);

    OMP_PARALLEL_FOR
    for (int32_t b = 0; b < nb; ++b) {
        tLweExtractLweSample(u[b], acc[b], &accum_params->extracted_lweparams, accum_params);
        compactKeySwitch(result[b], keys->ks_compact, u[b], n);
    }

    for (int32_t b = 0; b < nb; ++b) {
        delete_LweSample(u[b]);
        delete_TLweSample(acc[b]);
        delete[] bara[b];
    }
    delete[] u;
    delete[] bara;
    delete[] acc;
    delete_TorusPolynomial(tvrot);
    delete_TorusPolynomial(tv);
}

EXPORT void tfhe_blindRotate_FFT_block_batch(TLweSample **accum, const TGswSampleFFT *bk,
                                             const int32_t **bara, int32_t nb, int32_t n,
                                             int32_t ell, const TGswParams *bk_params,
                                             int32_t nthreads) {
    if (nb <= 0) return;
    if (nthreads <= 0) nthreads = 1;
    const TLweParams *ap = bk_params->tlwe_params;
    const int32_t k = ap->k;
    const int32_t l = bk_params->l;
    const int32_t kpl = bk_params->kpl;
    const int32_t N = ap->N;

    OMP_PARALLEL {
        IntPolynomial *deca = new_IntPolynomial_array(kpl, N);
        LagrangeHalfCPolynomial *decaFFT = new_LagrangeHalfCPolynomial_array(kpl * nb, N);
        TLweSampleFFT **accF = new TLweSampleFFT *[nb];
        TLweSampleFFT **prodF = new TLweSampleFFT *[nb];
        TLweSampleFFT **rotF = new TLweSampleFFT *[nb];
        for (int32_t b = 0; b < nb; ++b) {
            accF[b] = new_TLweSampleFFT(ap);
            prodF[b] = new_TLweSampleFFT(ap);
            rotF[b] = new_TLweSampleFFT(ap);
        }
        TLweSample *tmpCoeff = new_TLweSample(ap);
        LagrangeHalfCPolynomial *xaim1 = new_LagrangeHalfCPolynomial(N);

        for (int32_t start = 0; start < n; start += ell) {
            // One gadget decomposition per block and per ciphertext.
            OMP_FOR
            for (int32_t b = 0; b < nb; ++b) {
                tLweFFTClear(accF[b], ap);
                for (int32_t i = 0; i <= k; ++i)
                    tGswTorus32PolynomialDecompH(deca + i * l, accum[b]->a + i, bk_params);
                for (int32_t p = 0; p < kpl; ++p)
                    IntPolynomial_ifft(decaFFT + b * kpl + p, deca + p);
            }

            const int32_t len = (n - start < ell) ? n - start : ell;
            for (int32_t j = 0; j < len; ++j) {
                const TGswSampleFFT *bki = bk + start + j;
                // Inner loop over ciphertexts: the same bki stays in cache.
                OMP_FOR
                for (int32_t b = 0; b < nb; ++b) {
                    const int32_t ai = bara[b][start + j];
                    if (ai == 0) continue;
                    tLweFFTClear(prodF[b], ap);
                    for (int32_t p = 0; p < kpl; ++p)
                        tLweFFTAddMulRTo(prodF[b], decaFFT + b * kpl + p, bki->all_samples + p, ap);
                    LagrangeHalfCPolynomialSetXaiMinusOne(xaim1, ai);
                    for (int32_t t = 0; t <= k; ++t) {
                        LagrangeHalfCPolynomialMul(&rotF[b]->a[t], &prodF[b]->a[t], xaim1);
                        LagrangeHalfCPolynomialAddTo(&accF[b]->a[t], &rotF[b]->a[t]);
                    }
                }
            }

            OMP_FOR
            for (int32_t b = 0; b < nb; ++b) {
                tLweFromFFTConvert(tmpCoeff, accF[b], ap);
                tLweAddTo(accum[b], tmpCoeff, ap);
            }
        }

        delete_LagrangeHalfCPolynomial(xaim1);
        delete_TLweSample(tmpCoeff);
        for (int32_t b = 0; b < nb; ++b) {
            delete_TLweSampleFFT(rotF[b]);
            delete_TLweSampleFFT(prodF[b]);
            delete_TLweSampleFFT(accF[b]);
        }
        delete[] rotF;
        delete[] prodF;
        delete[] accF;
        delete_LagrangeHalfCPolynomial_array(kpl * nb, decaFFT);
        delete_IntPolynomial_array(kpl, deca);
    }
}

EXPORT void tfhe_bootstrap_FFT_block_batch(LweSample **result,
                                           const LweBootstrappingKeyFFT *bk,
                                           Torus32 mu, const LweSample **x,
                                           int32_t nb, int32_t ell, int32_t nthreads) {
    if (nb <= 0) return;
    if (nthreads <= 0) nthreads = 1;
    const TGswParams *bk_params = bk->bk_params;
    const TLweParams *accum_params = bk->accum_params;
    const LweParams *in_params = bk->in_out_params;
    const int32_t N = accum_params->N;
    const int32_t Nx2 = 2 * N;
    const int32_t n = in_params->n;

    TLweSample **acc = new TLweSample *[nb];
    TorusPolynomial *tv = new_TorusPolynomial(N);
    TorusPolynomial *tvrot = new_TorusPolynomial(N);
    LweSample **u = new LweSample *[nb];
    int32_t **bara = new int32_t *[nb];
    for (int32_t i = 0; i < N; ++i) tv->coefsT[i] = mu;
    for (int32_t b = 0; b < nb; ++b) {
        const int32_t barb = modSwitchFromTorus32(x[b]->b, Nx2);
        if (barb != 0) torusPolynomialMulByXai(tvrot, Nx2 - barb, tv);
        else torusPolynomialCopy(tvrot, tv);
        acc[b] = new_TLweSample(accum_params);
        tLweNoiselessTrivial(acc[b], tvrot, accum_params);
        bara[b] = new int32_t[n];
        for (int32_t i = 0; i < n; ++i) bara[b][i] = modSwitchFromTorus32(x[b]->a[i], Nx2);
        u[b] = new_LweSample(&accum_params->extracted_lweparams);
    }

    tfhe_blindRotate_FFT_block_batch(acc, bk->bkFFT, (const int32_t **) bara, nb, n,
                                     ell, bk_params, nthreads);

    OMP_PARALLEL_FOR
    for (int32_t b = 0; b < nb; ++b) {
        tLweExtractLweSample(u[b], acc[b], &accum_params->extracted_lweparams, accum_params);
        lweKeySwitch(result[b], bk->ks, u[b]);
    }

    for (int32_t b = 0; b < nb; ++b) {
        delete_LweSample(u[b]);
        delete_TLweSample(acc[b]);
        delete[] bara[b];
    }
    delete[] u;
    delete[] bara;
    delete[] acc;
    delete_TorusPolynomial(tvrot);
    delete_TorusPolynomial(tv);
}
