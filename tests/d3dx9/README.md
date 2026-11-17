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
