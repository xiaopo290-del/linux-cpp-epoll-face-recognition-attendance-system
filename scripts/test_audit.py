"""Run on a copy. Negative cases must be rejected before reporting metrics."""
from pathlib import Path
import csv, tempfile, unittest
from audit_lfw import read_csv,write_csv,validate,measure,auc,check_status

ROOT=Path(__file__).resolve().parents[1]/'results'
class Check(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.labels=(ROOT/'pairs.txt').read_text().splitlines()[1:]
        cls.rows=validate(ROOT/'lfw6000.csv',cls.labels,False)
    def test_counts(self):
        stats=measure(self.rows,'distance')
        self.assertEqual([stats[k] for k in ('TP','TN','FP','FN','failed_same','failed_different')],[2631,2704,16,40,329,280])
    def test_status(self):
        labels=['A 1 2','A 1 3','A 2 3']
        rows=[dict(pair_id=i,status=s,faces_a=a,faces_b=b) for i,(s,a,b) in enumerate(
            [('zero_face',0,1),('zero_face',0,2),('multi_face',1,2)])]
        check_status(rows,labels)
        rows[1].update(faces_a=1,status='multi_face')
        with self.assertRaises(ValueError):check_status(rows,labels)
        with self.assertRaises(ValueError):
            check_status([dict(pair_id=i,status=s) for i,s in enumerate(['ok','ok','face_count'])],labels)

    def test_ties(self):
        self.assertEqual(auc([{'same':y,'euclidean128':'0.4'} for y in ('0','1')],'distance'),.5)
    def test_bad_inputs(self):
        with tempfile.TemporaryDirectory() as d:
            f=Path(d)/'case.csv'
            for case in ['missing','label','decision','zero','duplicate']:
                rows=[r.copy() for r in self.rows]
                if case=='missing':rows.pop()
                elif case=='label':rows[300]['same']='1'
                elif case=='decision':rows[0]['match_distance']='0'
                elif case=='zero':next(r for r in rows if r['status']!='ok')['euclidean128']='0'
                else:rows[1]=rows[0]
                write_csv(f,rows)
                with self.subTest(case=case), self.assertRaises(ValueError):
                    validate(f,self.labels,False)
if __name__=='__main__':unittest.main(verbosity=2)
