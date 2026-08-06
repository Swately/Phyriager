#include <stdio.h>
#include <stdlib.h>

//Practica 5 Teoria Computacional
//Ramos Mendoza Eduardo

typedef struct RamaDetransicion{
	int final, inicial, ramas;
	char estado, **transiciones;
	struct RamaDetransicion *next;
}RamaDetransicion;

typedef struct Txt{
	FILE* txt;
}TXT;
void Configuracion(RamaDetransicion**);
void push(RamaDetransicion**, char);
void imprimirNodo(RamaDetransicion**);
void VerificarEstadoInicial(RamaDetransicion**, char);
void VerificarEstadoFinal(RamaDetransicion**, char);
void AsignarTransiciones(RamaDetransicion**, char*);
void Evaluacion(RamaDetransicion**, char*);
char Desplazamiento(RamaDetransicion**, char, char*, int);
int sizeofTransiciones(RamaDetransicion**, char);
void Verificacion(RamaDetransicion**, char);


TXT txt;


int main(){

	int conf=0, i=0, b=0;
	char *cadena;
	RamaDetransicion **automata;
	cadena=(char*)malloc(sizeof(char));
	automata=(RamaDetransicion**)malloc(sizeof(RamaDetransicion*));
		automata[0]=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
		automata[0]=NULL;
	Configuracion(automata);

	printf("Ingresa la cadena a procesar\n");
	scanf("%s", cadena);

	Evaluacion(automata, cadena);
	system("pause");

}

//Funcion de configuracion en la cual con un fgets se va obteniendo letra a letra el archivo de texto y separandolo por los saltos de linea y las comas.
void Configuracion(RamaDetransicion **r){

	txt.txt=fopen("Configuracion.txt", "r");
	char *entrada, *lenguaje, *transiciones;
	int i=0;
	entrada=(char*)malloc(2*sizeof(char));
	lenguaje=(char*)malloc(50*sizeof(char));
	transiciones=(char*)malloc(3*sizeof(char));

	while(fgets(entrada, 2, (FILE*)txt.txt)!=00){
		if(entrada[0]!=44){

			if(entrada[0]==10){
				break;
			}

			push(r,entrada[0]);
		}
	}

	while(fgets(entrada, 2, (FILE*)txt.txt)!=00){

		if(entrada[0]==10){
				break;
		}
		
			if(entrada[0]!=44){
				lenguaje[i]=entrada[0];
				i++;
			}
	}

	while(fgets(entrada, 2, (FILE*)txt.txt)!=00){
		if(entrada[0]==10){
			break;
		}

		if(entrada[0]!=44){
			VerificarEstadoInicial(r, entrada[0]);
		}
	}

	while(fgets(entrada, 2, (FILE*)txt.txt)!=00){
		if(entrada[0]==10){
			break;
		}

		if(entrada[0]!=44){
			VerificarEstadoFinal(r, entrada[0]);
		}
	}
	i=0;
	while(fgets(entrada, 2, (FILE*)txt.txt)!=00){

		if(entrada[0]!=44 && entrada[0]!=10){
			transiciones[i]=entrada[0];
			i++;
		}
		if(i==3){
			AsignarTransiciones(r, transiciones);
			i=0;
		}
	}

	imprimirNodo(r);
}

//Funcion push para crear y agregar elementos a la lista de los estados
void push(RamaDetransicion **r, char estado){

	RamaDetransicion *temp, *newElment;

	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	newElment=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));

	newElment->estado=estado;
	newElment->final=0;
	newElment->inicial=0;
	newElment->next=NULL;
	newElment->transiciones=NULL;
	newElment->ramas=0;
	temp=*r;

	if(temp==NULL){
		temp=newElment;
		*r=temp;
	}else{
		temp=*r;
		while(temp!=NULL){
			if(temp->next==NULL){
				temp->next=newElment;
				break;
			}
			temp=temp->next;
		}
	}
}

//Funcion para imprimir la lista
void imprimirNodo(RamaDetransicion **r){

	RamaDetransicion *temp;
	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));

	temp=*r;

	while(temp!=NULL){
		if(temp->inicial==1){
			printf("->");
		}

		printf("\t%c", temp->estado);
		if(temp->final==1){
			printf("*");
		}
		printf("\n");
		temp=temp->next;
	}
}

//Funcion que verifica el estado inicial del automata dependiendo del archivo de texto
void VerificarEstadoInicial(RamaDetransicion **r, char inicial){

	RamaDetransicion *temp;

	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	temp=*r;

	if(temp==NULL){
		return;
	}else{
		while(temp!=NULL){
			if(temp->estado==inicial){
				temp->inicial=1;
				break;
			}

			if(temp->estado!=inicial && temp->next==NULL){
				printf("Error en el archivo de configuracion\n");
				system("pause");
				exit(0);
			}
			temp=temp->next;
		}
	}
}

//Funcion que verifica el estado final del automata dependiendo del archivo de texto.
void VerificarEstadoFinal(RamaDetransicion **r, char final){

	RamaDetransicion *temp;

	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	temp=*r;

	if(temp==NULL){
		return;
	}else{
		while(temp!=NULL){
			if(temp->estado==final){
				temp->final=1;
				break;
			}

			if(temp->estado!=final && temp->next==NULL){
				printf("Error en el archivo de configuracion\n");
				system("pause");
				exit(0);
			}
			temp=temp->next;
		}
	}
}

//Funcion que asigna las transiciones a travez de un arreglo bidimencional.
void AsignarTransiciones(RamaDetransicion **r, char *transicion){

	RamaDetransicion *temp;
	int i=0, j=0;

	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	temp=*r;

	while(temp!=NULL){

		if(transicion[0]==temp->estado){

			if(temp->transiciones==NULL){
				temp->transiciones=(char**)malloc(sizeof(char*));
					temp->transiciones[0]=(char*)malloc(2*sizeof(char));
					temp->transiciones[0][0]=transicion[1];
					temp->transiciones[0][1]=transicion[2];
					for(j=0;j<2;j++){
					}
					temp->ramas++;
			}else{
				temp->transiciones=(char**)realloc(temp->transiciones, (temp->ramas+1)*sizeof(char*));

					temp->transiciones[temp->ramas]=(char*)malloc(2*sizeof(char));
					temp->transiciones[temp->ramas][0]=transicion[1];
					temp->transiciones[temp->ramas][1]=transicion[2];
					for(j=0;j<2;j++){
					}
					temp->ramas++;
			}
		}
		temp=temp->next;
	}
}

//Funcion que evalua el automata empezando desde el estado inicial
void Evaluacion(RamaDetransicion **r, char *cadena){

	int i=0, k=0;

	RamaDetransicion *temp;
	char ev, ini;

	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	ev=00;
	temp=*r;
	while(temp!=NULL){

		if(temp->inicial==1){
			ini=temp->estado;
		}
		temp=temp->next;
	}
	temp=*r;
	
	Desplazamiento(r, ini, cadena, 0);

}

//Funcion que va imprimiendo el desplazamiento del automata.
char Desplazamiento(RamaDetransicion **r,char estadoAct, char *cadena, int u){

	RamaDetransicion *temp;
	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	temp=*r;
	int i=0;
	if(cadena[u]==00){
		return estadoAct;
	}

	while(temp!=NULL){
		if(temp->estado==estadoAct){
			for(i=0;i<temp->ramas;i++){
				if(cadena[u]==temp->transiciones[i][0]){
					printf("d(%c,%c,%c)\n", temp->estado, cadena[u], temp->transiciones[i][1]);
					if(cadena[u+1]!=00){
						Desplazamiento(r, temp->transiciones[i][1], cadena, u+1);
					}
					if(cadena[u+1]==00){
						Verificacion(r, temp->transiciones[i][1]);
					}
				}
			}
		}
		temp=temp->next;
	}
}

//Funcion que verifica si la cadena es rechaza o aceptada
void Verificacion(RamaDetransicion **r, char vestado){

	RamaDetransicion *temp;
	temp=(RamaDetransicion*)malloc(sizeof(RamaDetransicion));
	temp=*r;

	while(temp!=NULL){
		if(temp->estado==vestado){
			if(temp->final==1){
				printf("Cadena Aceptada\n");
			}else{
				printf("Cadena Rechazada\n");
			}
		}
		temp=temp->next;
	}
}