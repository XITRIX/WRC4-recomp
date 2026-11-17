# D3DX9 math compatibility

Run `python3 tests/d3dx9/run_math.py` from the repository root. This builds and
executes the actual guest ABI wrappers without a GPU, game files, or dependency
SDK. It verifies stack cleanup, float stack argument decoding, x87 float returns,
aliasing, inverse/determinant identities, quaternion/matrix composition, projection
corners, transformation centers, and plane/vector geometry.

The implementation follows the documented D3DX row-vector conventions:

- [QuaternionMultiply](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dxquaternionmultiply): the rotation product is Q2 * Q1.
- [MatrixTransformation](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dxmatrixtransformation): scaling and rotation centers and optional identity inputs.
- [MatrixRotationYawPitchRoll](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dxmatrixrotationyawpitchroll): roll, then pitch, then yaw.
- [MatrixInverse](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dxmatrixinverse): a singular matrix returns NULL.
- [PlaneIntersectLine](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dxplaneintersectline): a parallel line returns NULL.

Tests use generated numerical inputs and independent geometric identities; no
original D3DX or game code/data is embedded.

The two profiled public exports `D3DXVec3TransformCoord` and
`D3DXVec3TransformNormal` explicitly select the native wrappers. Their kernels
preserve the original SSE float grouping and the lifted reciprocal refinement;
normals ignore translation. Tests cover 10,000 generated projective/vector
cases against independently rounded scalar operations, unaligned buffers,
output aliases with either input, surrounding-byte canaries, non-finite/zero-w
behavior, callee-saved registers, and stdcall cleanup. No array export is changed.
`WRC4_D3DX_MATH=0` delegates these calls to their raw original public exports;
the test runner also verifies this fallback in a separate process.

`python3 tests/d3dx9/run_surface_upload.py` compiles the production
`D3DXLoadSurfaceFromMemory` fast-path helper and guest ABI wrapper against
synthetic native surfaces. It checks exact ARGB bytes (including alpha), padded
pitch, source/destination rectangles, cache reuse and release, native failures,
buffer bounds, stack cleanup and the original-export fallback. Conversions,
scaling, palettes, color keys, special filters and active guest locks keep the
original D3DX path. `WRC4_D3DX_UPLOAD=0` tests that opt-out in a fresh process.
This verifies the transfer contract, not actual GPU presentation or its speed.
