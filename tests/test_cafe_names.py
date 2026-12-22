"""Green Hills name parsing is strictly offline and conservative."""

import unittest
from unittest.mock import patch

from tools import service_research
from tools.cafe_names import decode


class CafeNames(unittest.TestCase):
    def test_namespace_and_empty_list(self):
        self.assertEqual(
            decode("Initialize__Q2_2nn3actFv"),
            {
                "owner": "nn::act",
                "method": "Initialize",
                "parameters": [],
                "const": False,
                "static": False,
            },
        )

    def test_methods_preserve_qualifiers_and_special_names(self):
        string = decode("GetString__Q3_2nn2ec8DataSizeCFv")
        self.assertEqual(string["owner"], "nn::ec::DataSize")
        self.assertTrue(string["const"])
        self.assertFalse(string["static"])
        for method in ("__ct", "__dt"):
            with self.subTest(method=method):
                item = decode(method + "__Q3_2nn3olv12MainAppParamFv")
                self.assertEqual(item["method"], method)
                self.assertEqual(item["owner"], "nn::olv::MainAppParam")

    def test_wut_reference_and_repeats(self):
        # Actual WUT assembler labels. N23 repeats the third argument
        # twice, T2 repeats the second argument once.
        name = "Initialize__Q4_2nn3dlp4Cafe13ServerPrivateSFPbUcUiT2N23PQ4_2nn3cfg3CTR8UserName"
        item = decode(name)
        self.assertEqual(item["owner"], "nn::dlp::Cafe::ServerPrivate")
        self.assertTrue(item["static"])
        self.assertFalse(item["const"])
        self.assertEqual(
            item["parameters"],
            [
                "bool*",
                "unsigned char",
                "unsigned int",
                "unsigned char",
                "unsigned int",
                "unsigned int",
                "nn::cfg::CTR::UserName*",
            ],
        )
        self.assertEqual(
            decode(
                "FindStorageByVolumeId__Q2_2nn3spmFPQ3_2nn3spm12StorageIndexRCQ3_2nn3spm8VolumeId"
            )["parameters"],
            ["nn::spm::StorageIndex*", "const nn::spm::VolumeId&"],
        )

    def test_distinct_scalars_pointers_arrays_and_references(self):
        for suffix, expected in {
            "SclUlUL": ["signed char", "long", "unsigned long", "unsigned long long"],
            "PUiPA17_CcUi": ["unsigned int*", "const char (*)[17]", "unsigned int"],
            "RA3072_CUc": ["const unsigned char (&)[3072]"],
            "iN21T3": ["int", "int", "int", "int"],
            "PPCwRC4Name": ["const wchar_t**", "const Name&"],
            "PC16netconf_profile_i": ["const netconf_profile_*", "int"],
            "PCce": ["const char*", "..."],
        }.items():
            with self.subTest(suffix=suffix):
                self.assertEqual(
                    decode("Test__Q1_2nnF" + suffix)["parameters"], expected
                )

    def test_callback_has_its_own_parameter_scope(self):
        self.assertEqual(
            decode("Initialize__Q2_2nn2slFPFUiT1_PvPFPv_v")["parameters"],
            ["void* (*)(unsigned int, unsigned int)", "void (*)(void*)"],
        )
        self.assertEqual(
            decode("UpdateCommentAsync__Q2_2nn2fpFPCwPFQ2_2nn6ResultPv_vPv")[
                "parameters"
            ],
            ["const wchar_t*", "void (*)(nn::Result, void*)", "void*"],
        )
        self.assertIsNone(decode("Example__Q2_2nn2acFiPFT1_v"))
        self.assertIsNone(decode("Example__Q2_2nn2acFPFi_vT2"))

    def test_unsupported_and_malformed_names(self):
        for name in (
            None,
            17,
            b"Test__Q1_1xFv",
            "",
            "OSGetTime",
            "Tool__Fi",
            "__Q1_1xFv",
            "9tool__Q1_1xFv",
            "Test__Q01_1xFv",
            "Test__Q1_0Fv",
            "Test__Q0_Fv",
            "Test__Q1_1x",
            "Test__Q1_1xF",
            "Test__Q2_2nnFv",
            "Test__Q1_1éFv",
            "Test__Q1_1xFv\n",
            "Test__Q1_1xFv\0",
            "Test__Q1_1xSCFv",
            "Test__Q1_2xFv",
            "Test__Q1_1xFv_i",
            "Test__Q1_1xFvT1",
            "Test__Q1_1xFPP",
            "Test__Q1_1xFPC",
            "Test__Q1_1xFPFv",
            "Test__Q1_1xFPFv_",
            "Test__Q1_1xFPF_v",
            "Test__Q1_1xFPFv_i_",
            "Test__Q1_1xFPA0_c",
            "Test__Q1_1xFPA3v",
            "Test__Q1_1xFPA3_v",
            "Test__Q1_1xFT1",
            "Test__Q1_1xFiT0",
            "Test__Q1_1xFiT2",
            "Test__Q1_1xFiN11",
            "Test__Q1_1xFiN02",
            "Test__Q1_1xFiN2",
            "Test__Q1_1xFiv",
            "Test__Q1_1xFei",
            "Test__Q1_1xFUv",
            "Test__Q1_1xFRv",
            "Test__Q1_1xFRRi",
            "Test__Q1_1xFPQ2_2nn",
            "__dt__Q1_1xFi",
            "__ct__Q1_1xCFv",
            "__CPR9__Test__Q1_1xFv",
            "Test__tm__2_c__Q1_1xFv",
            "Test__Q1_11A__tm__2_LFv",
        ):
            with self.subTest(name=name):
                self.assertIsNone(decode(name))

    def test_resource_limits(self):
        for text in (
            "x" * 100000 + "__Q1_1xFv",
            "x__Q" + "9" * 230 + "_1xFv",
            "x__Q1_1xF" + "P" * 201 + "v",
            "x__Q1_1xF" + "PF" * 55 + "v" + "_v" * 55,
            "x__Q1_1xFi" + "N91" * 4,
            "x__Q1_1xF128" + "x" * 128 + "N91N91",
        ):
            with self.subTest(text=text[:40]):
                self.assertIsNone(decode(text))

    def test_research_annotation_cannot_promote_evidence(self):
        label = "Initialize__Q2_2nn3actFv"
        basic = "Free__Q2_2nn3actFPv"
        bad = "Example__Q2_2nn3actFT3"
        exported = "Done__Q2_2nn3actFv"
        reference = {
            ("nn_act", name): ("function", "", "")
            for name in (label, basic, bad, exported)
        }

        def public_files(_folder, source):
            if source == "latest":
                yield "include/nn/act/client.h", f'void Initialize() asm("{label}");'

        with (
            patch.object(
                service_research.wut_reference, "_index", return_value=reference
            ),
            patch.object(service_research, "files", public_files),
        ):
            rows = service_research.research(None, {"imp_nn_act_" + exported})
        present = {row["symbol"]: row for row in rows}
        self.assertNotIn(exported, present)
        self.assertNotIn("decoded", present[bad])
        self.assertEqual(present[basic]["kind"], "unresolved")
        self.assertEqual(present[basic]["references"], {})
        self.assertEqual(present[basic]["decoded"]["parameters"], ["void*"])
        self.assertEqual(present[label]["kind"], "label")
        self.assertEqual(present[label]["references"]["latest"]["kind"], "label")
        self.assertEqual(present[label]["decoded"]["parameters"], [])
