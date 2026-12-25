=============
Writing files
=============

This guide shows how to build a CDF file from scratch, and how to edit an existing one.
It is written for people who produce data: instrument teams, ground segments, archives.

If your mission provides a master CDF, start from it instead: see :doc:`masters`.

If you have not read it yet, :doc:`concepts` explains records, attributes and types.
Once you know how to write a file, :doc:`istp` shows how to make it follow the ISTP
conventions, so every tool can read it.

The recipe
==========

Building a file always follows the same steps:

1. Create an empty :class:`pycdfpp.CDF`.
2. Add the global attributes.
3. Add the time variable.
4. Add the data variables, with their attributes.
5. Add the support variables: labels, energy tables, and so on.
6. Save.

Here is a complete example. The rest of the page explains each step.

.. code-block:: python

    import numpy as np
    import pycdfpp
    from pycdfpp import DataType

    cdf = pycdfpp.CDF()

    cdf.add_attribute("Project", ["My mission"])
    cdf.add_attribute("PI_name", ["Ada Lovelace"])

    time = np.arange("2024-01-01", "2024-01-02", np.timedelta64(1, "m"),
                     dtype="datetime64[ns]")
    cdf.add_variable("Epoch", values=time)

    field = np.random.default_rng(0).normal(size=(len(time), 3)).astype(np.float32)
    cdf.add_variable("B", values=field, attributes={
        "UNITS": "nT",
        "DEPEND_0": "Epoch",
        "LABL_PTR_1": "B_labels",
        "FILLVAL": np.float32(-1e31),
    })

    cdf.add_variable("B_labels", values=np.array([["Bx", "By", "Bz"]]),
                     data_type=DataType.CDF_CHAR, is_nrv=True)

    pycdfpp.save(cdf, "my_mission.cdf")

Creating a file
===============

``pycdfpp.CDF()`` creates an empty file in memory. Nothing is written to disk until you
call :func:`pycdfpp.save`, so you can build the whole file in any order.

The sections below keep adding to the ``cdf`` of the example above.

Global attributes
=================

Add a global attribute with :meth:`pycdfpp.CDF.add_attribute`. Give it a name and a
**list of entries**. Most attributes have a single entry:

.. code-block:: python

    cdf.add_attribute("Mission_group", ["My mission"])

Long texts are usually split in several entries, one per line:

.. code-block:: python

    cdf.add_attribute("TEXT", [
        "Magnetic field measured by the MAG instrument.",
        "Calibrated in the spacecraft frame.",
    ])

Each entry can hold a string, numbers, or dates, and each gets its own type:

.. code-block:: python

    from datetime import datetime

    cdf.add_attribute("Calibration", [
        "version 3",                                      # CDF_CHAR
        np.array([1.0, 0.98, 1.02], dtype=np.float32),    # CDF_FLOAT
        [datetime(2024, 1, 1)],                           # CDF_TIME_TT2000
    ])

To force a type, pass one type per entry in ``entries_types``:

.. code-block:: python

    cdf.add_attribute("Orbit", [[1234]], entries_types=[DataType.CDF_INT4])

To change an attribute later, use ``set_values``. It replaces all the entries:

.. code-block:: python

    cdf.attributes["PI_name"].set_values(["Grace Hopper"])

Variables
=========

Add a variable with :meth:`pycdfpp.CDF.add_variable`. It returns the new variable.

.. code-block:: python

    temperature = cdf.add_variable("Temperature", values=np.full(len(time), 21.5))

The shape of ``values`` is ``(number of records, ...)``: one row per record. A scalar
per record gives a 1-D array. A 3-component vector per record gives ``(n, 3)``.

Adding a variable that already exists raises a ``ValueError``.

Choosing the type
-----------------

The type of the variable comes from the numpy dtype of ``values``:

.. list-table::
   :header-rows: 1

   * - numpy dtype
     - CDF type
   * - ``float64`` / ``float32``
     - ``CDF_DOUBLE`` / ``CDF_FLOAT``
   * - ``int8``, ``int16``, ``int32``, ``int64``
     - ``CDF_INT1``, ``CDF_INT2``, ``CDF_INT4``, ``CDF_INT8``
   * - ``uint8``, ``uint16``, ``uint32``
     - ``CDF_UINT1``, ``CDF_UINT2``, ``CDF_UINT4``
   * - ``uint64``
     - ``CDF_INT8``, when every value fits; CDF has no unsigned 64-bit type
   * - ``bool``
     - ``CDF_UINT1``: 0 or 1; CDF has no boolean type
   * - ``datetime64``
     - ``CDF_TIME_TT2000``
   * - strings (``str`` or ``bytes``)
     - ``CDF_UCHAR``

To get another type, pass ``data_type``:

.. code-block:: python

    cdf.add_variable("Epoch_ms", values=time, data_type=DataType.CDF_EPOCH)

Values are converted to that type only when none of them changes. ``int16`` values stored
as ``CDF_INT4``, or ``float64`` values that are whole numbers stored as ``CDF_INT4``, are
fine. ``1.5`` stored as ``CDF_INT4``, or ``-1`` as ``CDF_UINT1``, raise a ``ValueError``:
convert them yourself with ``values.astype(...)`` if that is what you want. The same rule
applies to attributes.

.. warning::

   **Use numpy arrays, not Python lists.** With a list of integers, ``pycdfpp`` picks
   the smallest type that can hold the values. ``[1, 2, 3]`` becomes ``CDF_UINT1``,
   which is probably not what you want. A numpy array keeps its exact dtype.

Time
----

Store time as numpy ``datetime64``. It becomes ``CDF_TIME_TT2000``, the recommended
time type:

.. code-block:: python

    cdf["Epoch"].type        # DataType.CDF_TIME_TT2000

See :doc:`time` for the other time types.

Strings
-------

Strings are stored with a fixed width: the longest string sets the width. ISTP tools
expect the ``CDF_CHAR`` type, so ask for it explicitly:

.. code-block:: python

    cdf.add_variable("Instrument_mode", values=np.array(["normal", "burst", "normal"]),
                     data_type=DataType.CDF_CHAR)

Variables that don't change with time
-------------------------------------

Labels, energy tables and other constants are stored once, as **non-record-varying**
(NRV) variables. Pass ``is_nrv=True``. The values you give are the variable's single
record:

.. code-block:: python

    cdf.add_variable("Energy", values=np.array([10.0, 100.0, 1000.0], dtype=np.float32),
                     is_nrv=True)
    cdf["Energy"].shape      # (1, 3): one record of 3 values

    cdf.add_variable("B_labels2", values=["Bx", "By", "Bz"], data_type=DataType.CDF_CHAR,
                     is_nrv=True)
    cdf["B_labels2"].shape   # (1, 3, 2): one record of 3 labels of 2 characters

Big arrays without a copy
-------------------------

A variable copies the values you give it. For big arrays, pass ``copy=False``: the variable
borrows the array instead, and saving writes straight from it. That saves the time of the
copy and its memory.

.. code-block:: python

    magnetic_field = np.random.random((1_000_000, 3))
    cdf.add_variable("B_big", values=magnetic_field, copy=False)

The variable reads the array when you save. Change the array before saving only if you
want the change saved. Reading or changing the variable's values makes it copy them
first; from then on it no longer depends on the array.

Only numeric arrays stored as they are can be borrowed. The array must be C-contiguous,
in native byte order, and its dtype must match the CDF type. Strings and times are
converted when set, so they are always copied. Otherwise ``copy=False`` raises a
``ValueError``: pass ``np.ascontiguousarray(values)``, or leave ``copy`` out.

Variable attributes
===================

Variable attributes hold one value each. Pass them as a dictionary when you create the
variable, or add them later with ``add_attribute``:

.. code-block:: python

    temperature = cdf["Temperature"]
    temperature.add_attribute("UNITS", "degC")
    temperature.add_attribute("DEPEND_0", "Epoch")

Read and change them through ``attributes``:

.. code-block:: python

    cdf["Temperature"].attributes["UNITS"].set_value("K")

Entries holding several strings
-------------------------------

An entry can hold several strings. CDF stores them as one string, the pieces separated by
``\N `` (backslash, N, space), and records how many there are in the entry's
``NumStrings`` field. Write the separator yourself, and ``pycdfpp`` counts the pieces:

.. code-block:: python

    cdf["B"].add_attribute("FIELDNAM", "First string\\N Second string")
    pycdfpp.save(cdf, "my_mission.cdf")

``pycdfpp`` gives the entry back the way it is stored, as one string:

.. code-block:: python

    back = pycdfpp.load("my_mission.cdf")
    back["B"].attributes["FIELDNAM"][0]     # 'First string\\N Second string'

The :doc:`cdflib` interface splits it, which is what ``cdflib`` users expect:

.. code-block:: python
    :class: no-playground

    import pycdfpp.cdflib as cdflib

    list(cdflib.CDF("my_mission.cdf").attget("FIELDNAM", "B").Data)
    # ['First string', 'Second string']

Getting the types right
-----------------------

Some attributes **must have the same type as their variable**: ``FILLVAL``,
``VALIDMIN``, ``VALIDMAX``, ``SCALEMIN``, ``SCALEMAX``. Plain Python numbers don't carry
a type, so ``pycdfpp`` has to guess, and it often guesses wrong:

.. code-block:: python

    cdf["B"].add_attribute("SCALEMIN", [-100.0])
    cdf["B"].attributes["SCALEMIN"].type()     # CDF_DOUBLE, but B is CDF_FLOAT!

Use numpy values with the right dtype instead, or pass the type explicitly:

.. code-block:: python

    cdf["B"].add_attribute("VALIDMIN", np.array([-1000, -1000, -1000], dtype=np.float32))
    cdf["B"].add_attribute("SCALEMAX", [100.0], DataType.CDF_FLOAT)

Fill values
-----------

:func:`pycdfpp.default_fill_value` returns the standard ISTP fill value for a type,
already with the right numpy dtype:

.. code-block:: python

    pycdfpp.default_fill_value(DataType.CDF_FLOAT)         # np.float32(-1e+31)
    pycdfpp.default_fill_value(DataType.CDF_INT2)          # np.int16(-32768)
    pycdfpp.default_fill_value(DataType.CDF_TIME_TT2000)   # 9999-12-31T23:59:59.999999999

    cdf["Epoch"].add_attribute("FILLVAL", pycdfpp.default_fill_value(DataType.CDF_TIME_TT2000))

.. _text-is-utf8:

Text is UTF-8
-------------

CDF text must be UTF-8. A Python ``str`` always is. Text from an old file, or ``bytes`` you
set yourself, may not be. ``pycdfpp`` then reads it as Latin-1, saves it as UTF-8, and shows a
:class:`pycdfpp.NotUtf8Warning` listing what it converted. Read that list: if the text wasn't
Latin-1, the saved text is wrong.

The strings of a variable all have the same length. When a converted one needs more room than
its trailing spaces or NULs give, all of them get longer. The pad value and ``FILLVAL`` are
lengthened with them.

To refuse to save such text, turn the warning into an error. It comes before the file is
opened, so an existing file is left as it was:

.. code-block:: python

    import warnings

    warnings.simplefilter("error", pycdfpp.NotUtf8Warning)

Pad values are the exception. The ones that aren't UTF-8 are filler bytes rather than text, so
they are never converted.

Pad values
----------

A file can leave records out ("sparse records"). Readers give those records the
variable's **pad value**. Set it when you create the variable, or later with the
``pad_value`` property. It takes a value of the variable's type, like an attribute:

.. code-block:: python

    cdf.add_variable("B_padded", np.zeros((10, 3), dtype=np.float32),
                     pad_value=np.float32(-1e31),
                     sparse_records=pycdfpp.SparseRecords.pad_sparse_records)

    cdf["B_padded"].pad_value = np.float32(0.0)   # change it
    cdf["B_padded"].pad_value = None              # the file declares no pad value

:func:`pycdfpp.default_pad_value` returns the value readers use when the file declares
none. :doc:`concepts` explains how readers fill missing records.

Virtual records
---------------

To leave records out of the file, pass a mask with one boolean per record, ``True`` for the
records not to store. Their values are ignored. Readers give them the pad value, or the
previous record with ``prev_sparse_records``:

.. code-block:: python

    virtual = np.zeros(10, dtype=bool)
    virtual[[2, 3, 7]] = True
    cdf.add_variable("B_virtual", np.arange(10.), pad_value=-1.,
                     sparse_records=pycdfpp.SparseRecords.pad_sparse_records,
                     virtual_records=virtual)
    pycdfpp.load(pycdfpp.save(cdf))["B_virtual"].values   # [0, 1, -1, -1, 4, 5, 6, -1, 8, 9]

    cdf["B_virtual"].virtual_records = None   # store every record

The last record must be stored: NASA's library can't read the records after the last one a
file stores, so saving refuses it.

``set_values`` stores every record: the variable loses its virtual records, with a warning.
Editing ``var.values`` in place keeps them, so the changes to virtual records aren't saved.

Changing a variable's values
============================

Use ``set_values`` with ``force=True``:

.. code-block:: python

    cdf["Temperature"].set_values(np.full(len(time), 22.0), force=True)

``force=True`` also lets you change the shape or the type of the variable. Without it,
``pycdfpp`` warns you: replacing values without ``force`` will become an error in a
future version. New values also keep the variable's type: ``int32`` values for a
``CDF_FLOAT`` variable raise a ``ValueError``, unless you pass ``data_type`` to convert
them, or ``force=True`` to change the type.

Copying from another file
=========================

Pass an existing variable to ``add_variable``: it is copied with its values and its
attributes. Pass an existing attribute to ``add_attribute``: it is copied with its values.

.. code-block:: python

    source = pycdfpp.load("my_mission.cdf")

    destination = pycdfpp.CDF()
    destination.add_attribute(source.attributes["Project"])
    for name in ("Epoch", "B", "B_labels"):
        destination.add_variable(source[name])

Copy the variables your attributes point to as well. ``B`` names ``Epoch`` in
``DEPEND_0`` and ``B_labels`` in ``LABL_PTR_1``: without them, ``destination`` would point to
variables it does not have.

Removing variables
==================

Use :meth:`pycdfpp.CDF.filter` with ``inplace=True``. It keeps what matches, and removes
everything else:

.. code-block:: python

    cdf.filter(variables=lambda v: v.name != "Instrument_mode", inplace=True)
    "Instrument_mode" in cdf      # False

Removing and renaming attributes
================================

``attributes`` filters the global attributes. ``variable_attributes`` filters the attributes
of every variable. Give it names or a pattern to keep them everywhere, or a function of the
variable and the attribute to target one variable:

.. code-block:: python

    cdf.filter(attributes=lambda a: a.name != "Generated_by", inplace=True)
    cdf.filter(variable_attributes=lambda v, a: not (v.name == "B" and a.name == "Frame"),
               inplace=True)

There is no rename: remove the attribute, then add it back under its new name.

.. code-block:: python

    cdf["B"].add_attribute("Frame", "GSE")
    frame = cdf["B"].attributes["Frame"]
    new = cdf.filter(variable_attributes=lambda v, a: not (v.name == "B" and a.name == "Frame"))
    new["B"].add_attribute("FRAME", frame[0], frame.type())

Without ``inplace=True``, ``frame`` still points into ``cdf``, which keeps its ``Frame``.

Editing an existing file
========================

Load it, change it, save it:

.. code-block:: python

    cdf = pycdfpp.load("my_mission.cdf")
    cdf.attributes["PI_name"].set_values(["Grace Hopper"])
    cdf["B"].attributes["UNITS"].set_value("nanoTesla")
    pycdfpp.save(cdf, "my_mission.cdf")

Saving over the file you loaded is safe: ``pycdfpp`` reads every value before it
overwrites the file.

Saving
======

To a file
---------

.. code-block:: python

    pycdfpp.save(cdf, "my_mission.cdf")      # raises OSError if the file can't be written

Forcing the file to the disk
----------------------------

``save`` returns once the file is in the OS cache. The OS writes it to the disk a few seconds
later: a crash or a power cut in between loses the file. With ``force_sync=True``, ``save`` only
returns once the file is on the disk:

.. code-block:: python

    pycdfpp.save(cdf, "my_mission.cdf", force_sync=True)

It is slower, so it is off by default. On a btrfs NVMe disk, 800 MB took 215 ms instead of
92 ms. Calling ``os.fsync`` after a plain ``save`` took 252 ms: on Linux, ``force_sync`` starts
writing to the disk while the rest of the file is still being saved.

To memory
---------

Leave out the file name to get the file content in memory. It is a read-only buffer:
write it, look at it or load it again without copying it.

.. code-block:: python

    content = pycdfpp.save(cdf)
    len(content)                       # the file size, in bytes
    memoryview(content)[:4].tobytes()  # b'\xcd\xf3\x00\x01': the CDF magic number
    with open("my_mission.cdf", "wb") as f:
        f.write(content)
    pycdfpp.load(content)

``bytes(content)`` makes a copy, for the APIs that only take a ``bytes`` object. For a big
file, the copy can take several times longer than saving.

Compressed
----------

Set ``compression`` on the file or on each variable before saving. :doc:`compression`
explains the options:

.. code-block:: python

    cdf.compression = pycdfpp.CompressionType.gzip_compression
    pycdfpp.save(cdf, "my_mission_compressed.cdf")

Checking the result
===================

Always read your file back once:

.. code-block:: python

    check = pycdfpp.load("my_mission.cdf")
    print(check)

Then check it against the ISTP conventions. The easiest way is to drop it in the
`CDFpp Explorer <https://sciqlop.github.io/CDFpp/>`_ and click **Validate**. See
:doc:`istp`.

One pitfall: stale references
=============================

``cdf["B"]`` gives you a lightweight reference into the file's internal storage. Adding
or removing variables can move that storage, and old references then point to freed
memory. Using them can crash Python.

.. code-block:: python

    b = cdf["B"]
    cdf.add_variable("New", values=np.zeros(3))
    b = cdf["B"]          # fetch it again after adding or removing variables
    print(b.shape)

The same holds for attributes: fetch ``var.attributes["NAME"]`` again after adding or
removing attributes on that variable. Values you already copied out, like
``cdf["B"].values`` or ``attrs["UNITS"].value``, are safe.
