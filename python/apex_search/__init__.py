"""APEX-Search v1.1.0 for Python — Ultra-Fast 100% Exact Static & Dynamic Sorted Search."""

from .core import ApexIndex, DynamicApexIndex, is_native_available

__version__ = "1.1.0"
__all__ = ["__version__", "ApexIndex", "DynamicApexIndex", "is_native_available"]
