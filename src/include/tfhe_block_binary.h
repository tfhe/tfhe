#ifndef TFHE_BLOCK_BINARY_H
#define TFHE_BLOCK_BINARY_H

///@file
///@brief Faster bootstrapping with block-binary LWE secrets.
///
/// The LWE secret is split into blocks of `ell` bits with at most one 1 per
/// block.  Blind rotation then needs only ceil(n/ell) external products
/// instead of n, with the same Fourier reuse as the classic CMUX loop.
/// Parameters follow C. Lee, S. Min, J. Seo, Y. Song,
/// "Faster TFHE Bootstrapping with Block Binary Keys" (ASIACCS 2023),
/// Table "128-bit Security level": ell=2->n=630, 3->687, 4->788.

#include "tfhe_core.h"
#include "tfhe_gate_bootstrapping_functions.h"

/** Key set with compact key switching: the TLWE key reuses the LWE key on
 *  its first n coefficients, so only N-n switching keys are needed. */
typedef struct BlockBinaryKeys {
    const TFheGateBootstrappingParameterSet *params;
    const LweKey *lwe_key;
    const TGswKey *tgsw_key;
    const LweBootstrappingKey *bk;
    const LweBootstrappingKeyFFT *bkFFT;
    const LweKeySwitchKey *ks_compact;
} BlockBinaryKeys;

EXPORT BlockBinaryKeys *new_block_binary_keys(int32_t minimum_lambda, int32_t ell);
EXPORT void delete_block_binary_keys(BlockBinaryKeys *keys);

/** Block-binary parameters. minimum_lambda must select the 128-bit set. */
EXPORT TFheGateBootstrappingParameterSet *
new_block_binary_gate_bootstrapping_parameters(int32_t minimum_lambda, int32_t ell);

/** Each block of ell bits has one 1 with probability ell/(ell+1), else all 0. */
EXPORT void blockBinaryLweKeyGen(LweKey *key, int32_t ell);

/** Full secret key set compatible with the gate bootstrapping API. */
EXPORT TFheGateBootstrappingSecretKeySet *
new_random_block_binary_gate_bootstrapping_secret_keyset(
        const TFheGateBootstrappingParameterSet *params, int32_t ell);

/** Blind rotation by the block-binary secret. */
EXPORT void tfhe_blindRotate_FFT_block(TLweSample *accum, const TGswSampleFFT *bk,
                                       const int32_t *bara, int32_t n, int32_t ell,
                                       const TGswParams *bk_params);

/** Gate bootstrapping with block-binary blind rotation. */
EXPORT void tfhe_bootstrap_FFT_block(LweSample *result, const LweBootstrappingKeyFFT *bk,
                                     Torus32 mu, const LweSample *x, int32_t ell);

/** Bootstrapping using the compact key-switching key. */
EXPORT void tfhe_bootstrap_fast(LweSample *result, const BlockBinaryKeys *keys,
                                Torus32 mu, const LweSample *x, int32_t ell);
EXPORT void tfhe_bootstrap_fast_batch(LweSample **result, const BlockBinaryKeys *keys,
                                      Torus32 mu, const LweSample **x, int32_t nb,
                                      int32_t ell, int32_t nthreads);

/** Batched block blind rotation with bootstrapping-key reuse. */
EXPORT void tfhe_blindRotate_FFT_block_batch(TLweSample **accum, const TGswSampleFFT *bk,
                                             const int32_t **bara, int32_t nb, int32_t n,
                                             int32_t ell, const TGswParams *bk_params,
                                             int32_t nthreads);

/** Batched version; nthreads <= 0 selects one thread. */
EXPORT void tfhe_bootstrap_FFT_block_batch(LweSample **result,
                                           const LweBootstrappingKeyFFT *bk,
                                           Torus32 mu, const LweSample **x,
                                           int32_t nb, int32_t ell, int32_t nthreads);

#endif // TFHE_BLOCK_BINARY_H
