/-!
  Correctness of the cache-hoisted blind rotation.

  The library processes one ciphertext at a time:

      for i in 0..n-1: acc_b <- f_i(acc_b)

  The batched API processes all ciphertexts in lockstep:

      for i in 0..n-1: for b in 0..nb-1: acc_b <- f_i(acc_b)

  This file proves the two loops give the same result for every b, whatever
  the per-iteration transformations f_i are.  It also proves that the
  negacyclic exponents X^a used by blind rotation compose by addition modulo
  2N, so every ciphertext receives the same rotation sequence.

  Core Lean only: no Mathlib dependency.
-/

namespace BatchRotation

variable {A : Type}

def stepBatch (f : A → A) (xs : List A) : List A := xs.map f

def applyAll (fs : List (A → A)) (x : A) : A := fs.foldl (fun acc f => f acc) x

def applyAllBatch (fs : List (A → A)) (xs : List A) : List A :=
  fs.foldl (fun accs f => stepBatch f accs) xs

theorem batch_preserves_semantics (fs : List (A → A)) (xs : List A) :
    applyAllBatch fs xs = xs.map (applyAll fs) := by
  induction fs generalizing xs with
  | nil =>
      have h : applyAll ([] : List (A → A)) = id := by funext x; rfl
      rw [h]
      simp [applyAllBatch]
  | cons f fs ih =>
      change applyAllBatch fs (xs.map f) = xs.map (applyAll (f :: fs))
      rw [ih (xs.map f)]
      have h : applyAll (f :: fs) = fun x => applyAll fs (f x) := by funext x; rfl
      rw [h]
      simp [List.map_map]

def rotate (N a e : Nat) : Nat := (e + a) % (2 * N)

theorem rot_compose (N a b e : Nat) (ha : a < 2 * N) :
    rotate N a (rotate N b e) = rotate N (a + b) e := by
  unfold rotate
  rw [← Nat.mod_eq_of_lt ha]
  rw [← Nat.add_mod]
  congr 1
  rw [Nat.mod_eq_of_lt ha, Nat.add_assoc, Nat.add_comm a b]

theorem rot_commute (N a b e : Nat) (ha : a < 2 * N) (hb : b < 2 * N) :
    rotate N a (rotate N b e) = rotate N b (rotate N a e) := by
  rw [rot_compose N a b e ha, rot_compose N b a e hb, Nat.add_comm a b]

end BatchRotation
