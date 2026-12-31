import java.io.*;
import java.nio.file.*;
import org.apache.lucene.document.*;
import org.apache.lucene.index.*;
import org.apache.lucene.search.*;
import org.apache.lucene.store.*;

class Reference {
    static int group(String t) {
        return switch(t) { case "-" -> 0; case "coffee" -> 1; case "shopab" -> 2; default -> -1; };
    }
    public static void main(String[] args) throws Exception {
        var dir = new ByteBuffersDirectory();
        try (var writer = new IndexWriter(dir, new IndexWriterConfig());
             var in = Files.newBufferedReader(Path.of("points"))) {
            String s;
            while ((s=in.readLine())!=null) {
                var f=s.split("\t");
                var doc=new Document();
                double lat=Double.parseDouble(f[1]),lon=Double.parseDouble(f[2]);
                doc.add(new LatLonPoint("p0",lat,lon));
                int g=group(f[3]);
                if(g>0) doc.add(new LatLonPoint("p"+g,lat,lon));
                doc.add(new StoredField("id",Integer.parseInt(f[0])));
                writer.addDocument(doc);
            }
            writer.forceMerge(1);
        }
        try (var reader=DirectoryReader.open(dir)) {
            var search=new IndexSearcher(reader);
            var fields=reader.storedFields();
            var ids=new int[reader.maxDoc()];
            for(int i=0;i<ids.length;i++) ids[i]=fields.document(i).getField("id").numericValue().intValue();
            var in=new BufferedReader(new InputStreamReader(System.in));
            String s;
            while((s=in.readLine())!=null) {
                var f=s.split("\t");
                var result=LatLonPoint.nearest(search,"p"+group(f[4]),Double.parseDouble(f[0]),Double.parseDouble(f[1]),16);
                var out=new StringBuilder();
                for(var hit:result.scoreDocs) out.append(ids[hit.doc]).append(' ');
                System.out.println(out);
            }
        }
    }
}
